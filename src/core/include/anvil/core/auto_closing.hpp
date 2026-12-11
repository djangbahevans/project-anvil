#pragma once

#include "anvil/core/highlighter.hpp"
#include "anvil/core/indent_rules.hpp"
#include "anvil/core/language_pairs.hpp"
#include "anvil/core/text.hpp"

#include <cstddef>
#include <string_view>

namespace anvil::core {

// `editor.autoClosingBrackets`, `editor.autoClosingQuotes` and `editor.autoClosingComments`.
enum class AutoClosing { always, language_defined, before_whitespace, never };

// `editor.autoClosingDelete` and `editor.autoClosingOvertype`: whether Backspace between the two
// characters of a pair removes both, and whether typing a closing character steps over the same
// one, for any pair, only for a closing character that typing inserted (`auto`), or for none.
enum class AutoClosingEdit { always, inserted, never };

// `editor.autoSurround`.
enum class AutoSurround { language_defined, quotes, brackets, never };

// What typing needs to know to complete and surround pairs and to indent.
struct TypingRules {
    // The pairs of the language; null completes and surrounds nothing.
    const PairRules* pairs = nullptr;
    AutoClosing brackets = AutoClosing::language_defined;
    AutoClosing quotes = AutoClosing::language_defined;
    AutoClosing comments = AutoClosing::language_defined;
    AutoSurround surround = AutoSurround::language_defined;
    AutoClosingEdit delete_pairs = AutoClosingEdit::inserted;
    AutoClosingEdit overtype = AutoClosingEdit::inserted;
    // Tells strings and comments apart for `notIn` and for the balance of brackets; with null
    // the whole text is ordinary code.
    const Highlighter* highlighter = nullptr;
    // The brackets and indentation rules of the language; null keeps the indentation of lines.
    const IndentSupport* indent = nullptr;
    AutoIndent auto_indent = AutoIndent::full;
    // How the document is indented.
    Indentation indentation{};
    // `editor.trimAutoWhitespace`: indentation that Enter or Tab left alone on a line goes with
    // the next edit.
    bool trim_auto_whitespace = true;

    IndentContext indent_context(const Text& text) const {
        return {text, highlighter, indent, indentation, auto_indent};
    }
};

// What `notIn` can name.
enum class TokenType { other, comment, string, regex };

// The kind of token of a TextMate-style scope, such as `string.quoted.double`.
TokenType token_type_of(std::string_view scope);

// The kind of token of the character before `offset`, or of the first character of the line for
// an offset at its start.
TokenType token_type_before(const Highlighter& highlighter, const Text& text, std::size_t offset);

// The most lines that the highlighter is asked about by has_unmatched_closing_bracket_after.
inline constexpr std::size_t max_balance_lines = 1000;

// Whether a closing bracket of the kind that `open` starts is at or after `offset` with no
// opening bracket for it, so that typing `open` there pairs with it. The tokens of
// `pairs.brackets` count, including delimiters of several characters; the longest matching
// token wins. Closing an outer pair leaves its unfinished inner pairs unmatched. A highlighter
// leaves out brackets in strings, comments and regular expressions, and is asked only
// when the plain text has such a closer. False for a text of more than `max_highlighted_bytes`,
// and when telling would take more than `max_balance_lines`.
bool has_unmatched_closing_bracket_after(const Text& text, std::size_t offset,
                                         std::string_view open, const PairRules& pairs,
                                         const Highlighter* highlighter);

} // namespace anvil::core
