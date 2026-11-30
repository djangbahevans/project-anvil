#pragma once

#include "anvil/core/language_comments.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::core {

struct CharacterPair {
    std::string open;
    std::string close;

    friend bool operator==(const CharacterPair&, const CharacterPair&) = default;
};

// A pair of which the closing part is inserted when the opening part is typed.
struct AutoClosingPair {
    std::string open;
    std::string close;
    // False for what `notIn` names: the pair is not completed inside such a token.
    bool in_string = true;
    bool in_comment = true;
    bool in_regex = true;

    friend bool operator==(const AutoClosingPair&, const AutoClosingPair&) = default;
};

// What a language configuration says about pairs of characters (`brackets`, `autoClosingPairs`,
// `surroundingPairs` and `autoCloseBefore`). A property that the configuration does not set, or
// that has no usable entry, is unset.
struct LanguagePairs {
    std::optional<std::vector<CharacterPair>> brackets;
    std::optional<std::vector<AutoClosingPair>> auto_closing;
    std::optional<std::vector<CharacterPair>> surrounding;
    std::optional<std::string> auto_close_before;

    bool empty() const {
        return !brackets && !auto_closing && !surrounding && !auto_close_before;
    }

    // The properties that `overlay` sets take the place of the ones here.
    LanguagePairs overlaid_with(const LanguagePairs& overlay) const;

    friend bool operator==(const LanguagePairs&, const LanguagePairs&) = default;
};

struct ReadPairs {
    LanguagePairs pairs;
    // What was wrong with the text, one message each; the entries that are right are still in
    // `pairs`.
    std::vector<std::string> problems;
};

// Reads the properties about pairs of a language configuration (JSON with comments and trailing
// commas) with VS Code's rules: `brackets` holds arrays of two strings, `autoClosingPairs` and
// `surroundingPairs` hold such arrays or objects with a string `open` and `close`, and an entry
// of `autoClosingPairs` can have a `notIn` array of strings. A wrong entry is left out.
ReadPairs read_language_pairs(std::string_view text);

// The pairs of a language of VS Code's built-in extensions and of `plaintext`, from
// `language_pairs_table.hpp`; null for a language that has none.
const LanguagePairs* builtin_language_pairs(std::string_view language_id);

// The pairs that apply while typing in a language, with VS Code's fallbacks: without
// `autoClosingPairs` the brackets close themselves, and without `surroundingPairs` the pairs that
// close surround.
struct PairRules {
    std::vector<AutoClosingPair> closing;
    std::vector<CharacterPair> surrounding;
    std::vector<CharacterPair> brackets;
    std::optional<std::string> auto_close_before;
    // The token that starts a block comment, or empty. A pair that opens one follows the setting
    // for comments.
    std::string block_comment_open;
};

PairRules pair_rules(const LanguagePairs& pairs, const LanguageComments& comments);

} // namespace anvil::core
