#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::core {

// A regular expression of a language configuration, in JavaScript's syntax.
struct RegExpSource {
    std::string pattern;
    std::string flags;

    friend bool operator==(const RegExpSource&, const RegExpSource&) = default;
};

// `indentationRules`: what a line says about the indentation of itself and of the lines after it.
struct IndentationRules {
    RegExpSource increase;
    RegExpSource decrease;
    std::optional<RegExpSource> indent_next_line;
    std::optional<RegExpSource> unindented_line;

    friend bool operator==(const IndentationRules&, const IndentationRules&) = default;
};

// `action.indent` of a rule for Enter.
enum class IndentAction { none, indent, indent_outdent, outdent };

// One of `onEnterRules`: what Enter does where the texts around the caret match.
struct OnEnterRule {
    RegExpSource before_text;
    std::optional<RegExpSource> after_text;
    std::optional<RegExpSource> previous_line_text;
    IndentAction action = IndentAction::none;
    std::string append_text;
    // Characters taken off the end of the indentation.
    std::size_t remove_text = 0;

    friend bool operator==(const OnEnterRule&, const OnEnterRule&) = default;
};

// What a language configuration says about indentation beyond its brackets. A property that the
// configuration does not set, or that has nothing usable, is unset.
struct LanguageIndentation {
    std::optional<IndentationRules> rules;
    std::optional<std::vector<OnEnterRule>> on_enter;
    // `folding.offSide`: blocks end with their indentation rather than with a closing line.
    std::optional<bool> off_side;

    bool empty() const {
        return !rules && !on_enter && !off_side;
    }

    // The properties that `overlay` sets take the place of the ones here.
    LanguageIndentation overlaid_with(const LanguageIndentation& overlay) const;

    friend bool operator==(const LanguageIndentation&, const LanguageIndentation&) = default;
};

struct ReadIndentation {
    LanguageIndentation indentation;
    // What was wrong with the text, one message each.
    std::vector<std::string> problems;
};

// Reads `indentationRules`, `onEnterRules` and `folding.offSide` of a language configuration (JSON
// with comments and trailing commas) with VS Code's rules: a regular expression is a string or an
// object with a `pattern` and optional `flags`, indentation rules need both an increase and a
// decrease pattern, and a rule for Enter needs `beforeText` and `action.indent`. Whether a pattern
// is valid is found out when it is compiled (see IndentSupport).
ReadIndentation read_language_indentation(std::string_view text);

// That of a language of VS Code's built-in extensions, from `language_indentation_table.hpp`;
// null for a language that has none.
const LanguageIndentation* builtin_language_indentation(std::string_view language_id);

} // namespace anvil::core
