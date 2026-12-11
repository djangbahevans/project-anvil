// VS Code's rules for completing, typing over, deleting and surrounding with pairs of characters
// (`cursorTypeEditOperations.ts` and `cursorDeleteOperations.ts`), and the tracking of the
// closing characters that typing inserted (`cursor.ts`).

#include "anvil/core/auto_closing.hpp"

#include "anvil/core/char_class.hpp"
#include "anvil/core/diagnostic_marks.hpp"
#include "anvil/core/editing.hpp"
#include "cursor_commands.hpp"

#include <algorithm>
#include <array>
#include <tuple>
#include <utility>

namespace anvil::core {
namespace {

constexpr std::string_view default_before_quotes = ";:.,=}])> \n\t";
constexpr std::string_view default_before_brackets = "'\"`;:.,=}])> \n\t";

bool is_quote(std::string_view character) {
    return character == "'" || character == "\"" || character == "`";
}

std::string_view last_character(std::string_view text) {
    std::size_t start = text.size();
    while (start > 0) {
        --start;
        if ((static_cast<unsigned char>(text[start]) & 0xC0) != 0x80) {
            break;
        }
    }
    return text.substr(start);
}

std::string_view first_character(std::string_view text) {
    std::size_t end = std::min<std::size_t>(1, text.size());
    while (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) {
        ++end;
    }
    return text.substr(0, end);
}

struct CaretLine {
    std::string text;
    std::size_t column = 0;

    std::string_view before() const {
        return std::string_view(text).substr(0, column);
    }
    std::string_view after() const {
        return std::string_view(text).substr(column);
    }
};

CaretLine caret_line(const Text& text, std::size_t offset) {
    const std::size_t line = text.position_at(offset).line;
    return {text.line(line), offset - text.line_start(line)};
}

bool all_carets(const std::vector<Selection>& selections) {
    return std::ranges::all_of(selections,
                               [](const Selection& selection) { return selection.empty(); });
}

// The pair with the longest opening part that typing `character` completes at every caret.
const AutoClosingPair* opened_pair(const Text& text, const std::vector<Selection>& selections,
                                   std::string_view character, const PairRules& pairs) {
    const AutoClosingPair* result = nullptr;
    for (const AutoClosingPair& pair : pairs.closing) {
        if (!pair.open.ends_with(character) ||
            (result && pair.open.size() <= result->open.size())) {
            continue;
        }
        const std::string_view typed_before =
            std::string_view(pair.open).substr(0, pair.open.size() - character.size());
        const bool matches = std::ranges::all_of(selections, [&](const Selection& selection) {
            return caret_line(text, selection.active).before().ends_with(typed_before);
        });
        if (matches) {
            result = &pair;
        }
    }
    return result;
}

// The closing part of the longest other pair that `pair` contains, such as `*/` of `/*` in
// `/**`: it is there already once the shorter pair was completed.
std::string_view contained_close(const AutoClosingPair& pair, const PairRules& pairs) {
    if (pair.open.size() <= 1) {
        return {};
    }
    const AutoClosingPair* result = nullptr;
    for (const AutoClosingPair& candidate : pairs.closing) {
        if (!candidate.close.empty() && candidate.open != pair.open &&
            pair.open.find(candidate.open) != std::string::npos &&
            pair.close.ends_with(candidate.close) &&
            (!result || candidate.open.size() > result->open.size())) {
            result = &candidate;
        }
    }
    return result ? std::string_view(result->close) : std::string_view{};
}

// Whether the text starts with a closing part and not also with an opening part of a pair.
bool before_closing_part(std::string_view after, const PairRules& pairs) {
    bool closing = false;
    for (const AutoClosingPair& pair : pairs.closing) {
        if (!pair.open.empty() && after.starts_with(pair.open)) {
            return false;
        }
        closing = closing || (!pair.close.empty() && after.starts_with(pair.close));
    }
    return closing;
}

bool allowed_before(std::string_view after, AutoClosing strategy, bool quote,
                    const PairRules& pairs) {
    if (strategy == AutoClosing::always) {
        return true;
    }
    std::string_view set = " \t";
    if (strategy == AutoClosing::language_defined) {
        set = pairs.auto_close_before ? std::string_view(*pairs.auto_close_before)
              : quote                 ? default_before_quotes
                                      : default_before_brackets;
    }
    return set.find(first_character(after)) != std::string_view::npos;
}

bool allowed_in(const AutoClosingPair& pair, TokenType token) {
    switch (token) {
    case TokenType::comment:
        return pair.in_comment;
    case TokenType::string:
        return pair.in_string;
    case TokenType::regex:
        return pair.in_regex;
    case TokenType::other:
        break;
    }
    return true;
}

// What typing `character` at the carets completes: the opening part it ends and the closing part
// to insert. Nothing when the pair is not completed at every caret.
std::optional<CharacterPair> pair_to_close(const Text& text,
                                           const std::vector<Selection>& selections,
                                           std::string_view character, const TypingRules& rules) {
    if (!all_carets(selections)) {
        return std::nullopt;
    }
    const PairRules& pairs = *rules.pairs;
    const AutoClosingPair* pair = opened_pair(text, selections, character, pairs);
    if (!pair) {
        return std::nullopt;
    }
    const bool quote = is_quote(character);
    const bool comment = !quote && !pairs.block_comment_open.empty() &&
                         pair->open.find(pairs.block_comment_open) != std::string::npos;
    const AutoClosing strategy = quote ? rules.quotes : comment ? rules.comments : rules.brackets;
    if (strategy == AutoClosing::never) {
        return std::nullopt;
    }
    const std::string_view contained = contained_close(*pair, pairs);
    bool contained_everywhere = true;
    for (const Selection& selection : selections) {
        const CaretLine line = caret_line(text, selection.active);
        const std::string_view after = line.after();
        contained_everywhere = contained_everywhere && after.starts_with(contained);
        if (!after.empty() && !before_closing_part(after, pairs) &&
            !allowed_before(after, strategy, quote, pairs)) {
            return std::nullopt;
        }
        if (!quote && !comment && strategy != AutoClosing::always &&
            has_unmatched_closing_bracket_after(text, selection.active, pair->open, pairs,
                                                rules.highlighter)) {
            return std::nullopt;
        }
        // A quote after a word closes something, or is an apostrophe.
        if (pair->open.size() == 1 && (character == "'" || character == "\"") &&
            strategy != AutoClosing::always && !line.before().empty() &&
            is_word_character(decode_code_point(last_character(line.before()), 0))) {
            return std::nullopt;
        }
        if (rules.highlighter &&
            !allowed_in(*pair, token_type_before(*rules.highlighter, text, selection.active))) {
            return std::nullopt;
        }
    }
    std::string close = pair->close;
    if (contained_everywhere) {
        close.resize(close.size() - contained.size());
    }
    return CharacterPair{pair->open, std::move(close)};
}

// The closing part to put around the selections when `character` is typed, or null when it
// replaces them.
const std::string* surrounding_close(const Text& text, const std::vector<Selection>& selections,
                                     std::string_view character, const TypingRules& rules) {
    const bool quote = is_quote(character);
    const bool enabled = rules.surround == AutoSurround::language_defined ||
                         rules.surround == (quote ? AutoSurround::quotes : AutoSurround::brackets);
    if (!enabled) {
        return nullptr;
    }
    const auto& pairs = rules.pairs->surrounding;
    const auto found = std::find_if(pairs.rbegin(), pairs.rend(), [&](const CharacterPair& pair) {
        return pair.open == character;
    });
    if (found == pairs.rend()) {
        return nullptr;
    }
    for (const Selection& selection : selections) {
        if (selection.empty()) {
            return nullptr;
        }
        const std::string selected =
            text.slice(selection.start(), selection.end() - selection.start());
        // A selection of nothing but blanks is replaced, and so is a quote by a quote.
        if (selected.find_first_not_of(" \t\n") == std::string::npos ||
            (quote && is_quote(selected))) {
            return nullptr;
        }
    }
    return &found->close;
}

struct BracketToken {
    std::string_view text;
    bool closing = false;
};

struct Brackets {
    const std::vector<CharacterPair>& pairs;
    std::vector<BracketToken> tokens;
    std::array<bool, 256> starts{};

    explicit Brackets(const std::vector<CharacterPair>& configured) : pairs(configured) {
        for (const CharacterPair& pair : pairs) {
            if (pair.open.empty() || pair.close.empty()) {
                continue;
            }
            tokens.push_back({pair.open, false});
            tokens.push_back({pair.close, true});
            starts[static_cast<unsigned char>(pair.open.front())] = true;
            starts[static_cast<unsigned char>(pair.close.front())] = true;
        }
        // The longest token wins; a token that also closes a pair is a closer in VS Code's tree.
        std::ranges::sort(tokens, [](const BracketToken& a, const BracketToken& b) {
            return std::tuple(a.text.size(), a.closing) > std::tuple(b.text.size(), b.closing);
        });
    }

    bool closes(std::string_view open, std::string_view close) const {
        return std::ranges::any_of(pairs, [&](const CharacterPair& pair) {
            return pair.open == open && pair.close == close;
        });
    }
};

// Whether a closer of `wanted` at or after `offset` has no opener, counting the configured
// bracket tokens for which `in_code` says true. False as soon as it cannot tell.
template <typename InCode>
bool unmatched_after(const Text& text, std::size_t offset, const Brackets& brackets,
                     std::string_view wanted, const InCode& in_code) {
    std::vector<std::string_view> waiting;
    for (std::size_t at = 0; at < text.size();) {
        const std::string_view chunk = text.chunk_at(at);
        std::size_t i = 0;
        while (i < chunk.size()) {
            if (!brackets.starts[static_cast<unsigned char>(chunk[i])]) {
                ++i;
                continue;
            }
            const std::string_view rest = chunk.substr(i);
            const auto token =
                std::ranges::find_if(brackets.tokens, [&](const BracketToken& candidate) {
                    // Rope leaves can split a delimiter, so a short suffix needs the following
                    // leaf.
                    if (candidate.text.front() != rest.front()) {
                        return false;
                    }
                    return candidate.text.size() <= rest.size()
                               ? rest.starts_with(candidate.text)
                               : text.slice(at + i, candidate.text.size()) == candidate.text;
                });
            if (token == brackets.tokens.end()) {
                ++i;
                continue;
            }
            const std::size_t start = at + i;
            i += token->text.size();
            const std::optional<bool> counted = in_code(start, token->text.size());
            if (!counted) {
                return false;
            }
            if (!*counted) {
                continue;
            }
            if (!token->closing) {
                waiting.push_back(token->text);
                continue;
            }
            const auto matching =
                std::find_if(waiting.rbegin(), waiting.rend(), [&](std::string_view open) {
                    return brackets.closes(open, token->text);
                });
            if (matching != waiting.rend()) {
                waiting.erase(std::prev(matching.base()), waiting.end());
            } else if (start >= offset && brackets.closes(wanted, token->text)) {
                return true;
            }
        }
        at += i;
    }
    return false;
}

} // namespace

TokenType token_type_of(std::string_view scope) {
    if (scope.starts_with("constant.character.escape")) {
        return TokenType::string;
    }
    bool string = false;
    bool regex = false;
    std::size_t start = 0;
    while (start <= scope.size()) {
        const std::size_t end = std::min(scope.find('.', start), scope.size());
        const std::string_view part = scope.substr(start, end - start);
        if (part == "comment") {
            return TokenType::comment;
        }
        string = string || part == "string";
        regex = regex || part == "regex" || part == "regexp";
        start = end + 1;
    }
    return regex ? TokenType::regex : string ? TokenType::string : TokenType::other;
}

TokenType token_type_before(const Highlighter& highlighter, const Text& text, std::size_t offset) {
    const Position position = text.position_at(offset);
    const std::size_t column = position.column > 0 ? position.column - 1 : 0;
    for (const HighlightSpan& span : highlighter.spans(position.line)) {
        if (span.begin <= column && column < span.end) {
            return token_type_of(span.scope);
        }
    }
    return TokenType::other;
}

bool has_unmatched_closing_bracket_after(const Text& text, std::size_t offset,
                                         std::string_view open, const PairRules& pairs,
                                         const Highlighter* highlighter) {
    if (text.size() > max_highlighted_bytes) {
        return false;
    }
    std::string closing_starts;
    for (const CharacterPair& pair : pairs.brackets) {
        if (pair.open == open && !pair.close.empty()) {
            closing_starts += pair.close.front();
        }
    }
    if (closing_starts.empty()) {
        return false;
    }

    // Most typing has no such closer after it, which spares the walk from the start.
    bool any_after = false;
    for (std::size_t at = offset; !any_after && at < text.size();) {
        const std::string_view chunk = text.chunk_at(at);
        any_after = chunk.find_first_of(closing_starts) != std::string_view::npos;
        at += chunk.size();
    }
    if (!any_after) {
        return false;
    }
    const Brackets brackets(pairs.brackets);
    if (!unmatched_after(text, offset, brackets, open,
                         [](std::size_t, std::size_t) { return std::optional(true); })) {
        return false;
    }
    if (!highlighter) {
        return true;
    }

    // Asking the highlighter about a line costs far more than reading it, so it is asked only
    // about a text that looks unbalanced, and about a limited number of its lines.
    std::size_t asked = 0;
    std::optional<std::size_t> spans_line;
    std::vector<HighlightSpan> spans;
    return unmatched_after(text, offset, brackets, open,
                           [&](std::size_t at, std::size_t length) -> std::optional<bool> {
                               const Position position = text.position_at(at);
                               const Position end = text.position_at(at + length);
                               if (spans_line != position.line) {
                                   if (++asked > max_balance_lines) {
                                       return std::nullopt;
                                   }
                                   spans_line = position.line;
                                   spans = highlighter->spans(position.line);
                               }
                               return std::ranges::none_of(spans, [&](const HighlightSpan& span) {
                                   return span.begin < end.column && position.column < span.end &&
                                          token_type_of(span.scope) != TokenType::other;
                               });
                           });
}

EditOutcome EditController::type_character(std::string_view character, const TypingRules& rules) {
    pending_close_ = {};
    if (character == "\n" || character == "\r") {
        return insert_newline(rules);
    }
    if (!rules.pairs || character.empty()) {
        return type(character);
    }
    check_auto_closed();
    if (const auto indented = type_indented(character, rules)) {
        return *indented;
    }
    const Text& text = document_.text();
    const std::vector<Selection>& selections = document_.selections().all();

    // Typing a closing character steps over the same one after the caret, by default only one that
    // typing inserted.
    const bool closes = rules.overtype != AutoClosingEdit::never &&
                        std::ranges::any_of(rules.pairs->closing, [&](const AutoClosingPair& pair) {
                            return pair.close == character;
                        });
    const bool over =
        closes && std::ranges::all_of(selections, [&](const Selection& selection) {
            if (!selection.empty()) {
                return false;
            }
            const CaretLine line = caret_line(text, selection.active);
            // A quote after a backslash is part of the string.
            const bool escaped =
                is_quote(character) && line.column > 1 && line.before().back() == '\\';
            return line.after().starts_with(character) && !escaped &&
                   (rules.overtype == AutoClosingEdit::always || was_auto_closed(selection.active));
        });
    if (over) {
        std::vector<Selection> after;
        std::vector<Edit> edits;
        for (const Selection& selection : selections) {
            after.push_back(Selection::caret(selection.active + character.size()));
            edits.push_back(
                {selection.active, selection.active + character.size(), std::string(character)});
        }
        // Stepping over is an edit of its own that replaces the character with itself, as in VS
        // Code, so that undo puts the carets back; it goes on the undo step of the typing so far.
        if (!joins(EditKind::typing)) {
            return apply(std::move(edits), std::move(after), EditKind::typing, false);
        }
        const EditOutcome outcome =
            adopt(SelectionSet::from(std::move(after), document_.selections().primary_index()));
        last_selections_ = document_.selections();
        return outcome;
    }

    if (const auto pair = pair_to_close(text, selections, character, rules)) {
        // The typed part of a longer opening, such as the `*` of `/*`, is an undo step before
        // the one of the closing part (see close_typed_pair).
        if (pair->open.size() > character.size()) {
            const EditOutcome outcome = replace_selections(character, EditKind::typing, false);
            pending_open_ = character;
            pending_close_ = pair->close;
            return outcome;
        }
        return insert_pair(character, character, pair->close);
    }

    if (const std::string* close = surrounding_close(text, selections, character, rules)) {
        std::vector<Edit> edits;
        std::vector<Selection> after;
        std::size_t shift = 0;
        for (const Selection& selection : selections) {
            edits.push_back({selection.start(), selection.start(), std::string(character)});
            edits.push_back({selection.end(), selection.end(), *close});
            shift += character.size();
            after.push_back({selection.start() + shift, selection.end() + shift});
            shift += close->size();
        }
        return apply(std::move(edits), std::move(after), EditKind::none, false);
    }

    if (const auto closed = type_closer(character, rules)) {
        return *closed;
    }
    return type(character);
}

std::optional<EditOutcome> EditController::type_indented(std::string_view character,
                                                         const TypingRules& rules) {
    const Text& text = document_.text();
    const std::vector<Selection>& selections = document_.selections().all();
    std::vector<std::string> indentations;
    for (const Selection& selection : selections) {
        auto indentation =
            indentation_for_typed(rules.indent_context(text), selection, character, *rules.pairs);
        if (!indentation) {
            return std::nullopt;
        }
        indentations.push_back(std::move(*indentation));
    }
    const auto pair = pair_to_close(text, selections, character, rules);
    // The closing part of a longer opening is a step of its own (see close_typed_pair).
    const bool longer = pair && pair->open.size() > character.size();
    const std::string close = pair && !longer ? pair->close : std::string();

    const cursor_commands::Model model(text);
    const std::vector<cursor_commands::Sel> cursors =
        cursor_commands::cursors_of(model, document_.selections());
    std::vector<cursor_commands::Command> commands;
    for (const cursor_commands::Sel& cursor : cursors) {
        const Selection selection{model.offset(cursor.anchor), model.offset(cursor.active)};
        const auto at = std::ranges::find_if(
            selections, [&](const Selection& other) { return other.start() == selection.start(); });
        const std::size_t number = cursor.start().line;
        const std::string line = model.line(number);
        std::string typed = indentations[static_cast<std::size_t>(at - selections.begin())];
        if (const std::size_t first = line.find_first_not_of(" \t"); first != std::string::npos) {
            const std::size_t column = cursor.start().column - 1;
            typed += line.substr(std::min(first, column),
                                 std::max(first, column) - std::min(first, column));
        }
        typed += character;
        const std::size_t caret = typed.size();
        commands.push_back({.selection = cursor,
                            .ops = {{{{number, 1}, cursor.end()}, typed + close}},
                            .inverse = true,
                            .caret = caret,
                            .auto_whitespace = rules.trim_auto_whitespace && close.empty()});
    }
    const EditOutcome outcome = apply_typed(model, commands, cursors);
    if (!outcome.change) {
        return outcome;
    }
    if (longer) {
        pending_open_ = character;
        pending_close_ = pair->close;
    } else {
        remember_pairs(character, close);
    }
    return outcome;
}

std::optional<EditOutcome> EditController::type_closer(std::string_view character,
                                                       const TypingRules& rules) {
    const std::vector<Selection>& selections = document_.selections().all();
    if (selections.size() != 1 || !selections.front().empty()) {
        return std::nullopt;
    }
    const Text& text = document_.text();
    const std::size_t caret = selections.front().active;
    const auto match = matching_line_of_closer(rules.indent_context(text), caret, character);
    if (!match) {
        return std::nullopt;
    }
    const std::string matched = text.line(*match);
    const std::string indentation =
        normalize_indentation(std::string_view(matched).substr(
                                  0, std::min(matched.find_first_not_of(" \t"), matched.size())),
                              rules.indentation);
    const CaretLine line = caret_line(text, caret);
    const std::size_t found = line.text.find_first_not_of(" \t");
    const std::size_t first = found == std::string::npos ? line.column : found;
    const std::string typed =
        indentation +
        line.text.substr(std::min(first, line.column),
                         std::max(first, line.column) - std::min(first, line.column)) +
        std::string(character);
    const std::size_t start = caret - line.column;
    const EditOutcome outcome = apply(
        {{start, caret, typed}}, {Selection::caret(start + typed.size())}, EditKind::typing, true);
    // What is typed next is an undo step of its own.
    last_kind_ = EditKind::none;
    return outcome;
}

EditOutcome EditController::close_typed_pair() {
    const std::string open = std::exchange(pending_open_, {});
    const std::string close = std::exchange(pending_close_, {});
    if (close.empty()) {
        return {};
    }
    const Text& text = document_.text();
    const bool still_there =
        std::ranges::all_of(document_.selections().all(), [&](const Selection& selection) {
            return selection.empty() && caret_line(text, selection.active).before().ends_with(open);
        });
    return still_there ? insert_pair({}, open, close) : EditOutcome{};
}

EditOutcome EditController::insert_pair(std::string_view typed, std::string_view open,
                                        const std::string& close) {
    std::vector<Edit> edits;
    std::vector<Selection> after;
    std::size_t shift = 0;
    for (const Selection& selection : document_.selections().all()) {
        const std::size_t at = selection.active;
        edits.push_back({at, at, std::string(typed) + close});
        after.push_back(Selection::caret(at + shift + typed.size()));
        shift += typed.size() + close.size();
    }
    const EditOutcome outcome = apply(std::move(edits), std::move(after), EditKind::typing, false);
    if (outcome.change) {
        remember_pairs(open, close);
    }
    return outcome;
}

void EditController::remember_pairs(std::string_view open, std::string_view close) {
    if (close.empty()) {
        return;
    }
    // The carets are where the edit left them, which can include removals of white space.
    std::vector<AutoClosed> closed;
    for (const Selection& caret : document_.selections().all()) {
        closed.push_back({caret.active - open.size(), caret.active, caret.active + close.size()});
    }
    auto_closed_.push_back(std::move(closed));
    auto_closed_version_ = document_.version();
}

EditOutcome EditController::delete_backward(const TypingRules& rules) {
    check_auto_closed();
    if (!rules.pairs || rules.delete_pairs == AutoClosingEdit::never ||
        (rules.brackets == AutoClosing::never && rules.quotes == AutoClosing::never)) {
        return delete_backward();
    }
    const Text& text = document_.text();
    std::vector<Edit> edits;
    std::vector<Selection> after;
    std::size_t removed = 0;
    for (const Selection& selection : document_.selections().all()) {
        if (!selection.empty()) {
            return delete_backward();
        }
        const CaretLine line = caret_line(text, selection.active);
        if (line.before().empty() || line.after().empty()) {
            return delete_backward();
        }
        const std::string_view open = last_character(line.before());
        const std::string_view close = first_character(line.after());
        const bool pair =
            std::ranges::any_of(rules.pairs->closing, [&](const AutoClosingPair& candidate) {
                return candidate.open == open && candidate.close == close;
            });
        const AutoClosing strategy = is_quote(open) ? rules.quotes : rules.brackets;
        if (!pair || strategy == AutoClosing::never ||
            (rules.delete_pairs == AutoClosingEdit::inserted &&
             !was_auto_closed(selection.active))) {
            return delete_backward();
        }
        const std::size_t start = selection.active - open.size();
        // Carets whose pairs share a character delete the first of them.
        if (!edits.empty() && start < edits.back().end) {
            continue;
        }
        edits.push_back({start, selection.active + close.size(), {}});
        after.push_back(Selection::caret(start - removed));
        removed += open.size() + close.size();
    }
    return apply(std::move(edits), std::move(after), EditKind::deleting_backward, false);
}

void EditController::follow_outside_change(const DocumentChange& change) {
    follow_tracked(change);
    check_tracked();
}

bool EditController::was_auto_closed(std::size_t offset) const {
    return std::ranges::any_of(auto_closed_, [offset](const std::vector<AutoClosed>& action) {
        return std::ranges::any_of(
            action, [offset](const AutoClosed& closed) { return closed.close == offset; });
    });
}

void EditController::follow_auto_closed(const DocumentChange& change) {
    if (auto_closed_.empty()) {
        return;
    }
    // A change that was made without the controller says nothing about where the pairs went.
    if (change.version != auto_closed_version_ + 1) {
        auto_closed_.clear();
        return;
    }
    auto_closed_version_ = change.version;
    for (const TextChange& edit : change.changes) {
        // The enclosing range of a pair and its closing character are ranges that VS Code tracks
        // through edits, and that do not grow when text is typed at their edges.
        for (std::vector<AutoClosed>& action : auto_closed_) {
            for (AutoClosed& closed : action) {
                const std::size_t close = follow_range(closed.close, closed.end, edit).first;
                std::tie(closed.start, closed.end) = follow_range(closed.start, closed.end, edit);
                closed.close = close;
            }
        }
    }
}

void EditController::check_auto_closed() {
    if (auto_closed_.empty()) {
        return;
    }
    if (auto_closed_version_ != document_.version()) {
        auto_closed_.clear();
        return;
    }
    // A pair is forgotten once a selection is no longer inside it, or it spans lines.
    const std::vector<Selection>& selections = document_.selections().all();
    const Text& text = document_.text();
    std::erase_if(auto_closed_, [&](const std::vector<AutoClosed>& action) {
        if (selections.size() > action.size()) {
            return true;
        }
        for (const AutoClosed& closed : action) {
            if (text.position_at(closed.start).line != text.position_at(closed.end).line) {
                return true;
            }
        }
        for (std::size_t i = 0; i < selections.size(); ++i) {
            if (selections[i].start() <= action[i].start || selections[i].end() >= action[i].end) {
                return true;
            }
        }
        return false;
    });
}

} // namespace anvil::core
