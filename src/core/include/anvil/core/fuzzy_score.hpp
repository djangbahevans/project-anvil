#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::core {

// The scorer that VS Code uses to filter and order suggestions: a port of `fuzzyScore`,
// `fuzzyScoreGraceful`, `fuzzyScoreGracefulAggressive` and `anyScore` of
// `src/vs/base/common/filters.ts`. It is not the scorer of the quick pick (`fuzzy.hpp`).
//
// Text is UTF-16 and every position counts UTF-16 code units, as in VS Code. The caller passes each
// of the pattern and the word twice, as written and lower-cased; the two must have the same
// length, which holds when only ASCII letters are folded (`fold_ascii_case`). Only the first 128
// code units of the pattern and of the word take part in a match.

struct FuzzyScoreOptions {
    // The first character of the pattern may match anywhere, not only at a word start.
    bool first_match_can_be_weak = false;
    // A word that the pattern spells out completely scores 2 more.
    bool boost_full_match = true;
};

struct FuzzyScore {
    // The score of a match is above -100, which `default_score` uses for "nothing to match
    // against".
    int score = 0;
    // The offset in the word at which matching started.
    std::size_t word_start = 0;
    // The index in the word of each matched character, ascending.
    std::vector<std::size_t> positions;

    friend bool operator==(const FuzzyScore&, const FuzzyScore&) = default;
};

// The score of an item when there is nothing to match against: no matched position and a score
// below any that a match yields.
FuzzyScore default_score();

// Folds the ASCII letters of `text` to lower case.
std::u16string fold_ascii_case(std::u16string_view text);

// Matches `pattern`, from `pattern_start`, against `word`, from `word_start`. Nothing when it
// does not match.
std::optional<FuzzyScore> fuzzy_score(std::u16string_view pattern, std::u16string_view pattern_low,
                                      std::size_t pattern_start, std::u16string_view word,
                                      std::u16string_view word_low, std::size_t word_start,
                                      const FuzzyScoreOptions& options = {});

// Like `fuzzy_score`, and when the pattern has 3 characters or more, also tries a few patterns that
// have two neighboring characters swapped, as typos do (`cno` for `con`), and keeps the best
// match, with 3 less for a permutation. `aggressive` tries them even when the pattern matches.
std::optional<FuzzyScore> fuzzy_score_graceful(std::u16string_view pattern,
                                               std::u16string_view pattern_low,
                                               std::size_t pattern_start, std::u16string_view word,
                                               std::u16string_view word_low, std::size_t word_start,
                                               bool aggressive,
                                               const FuzzyScoreOptions& options = {});

// Matches the longest suffix of the pattern, among those that start in its first 13 characters,
// against the word, so that something is highlighted for a pattern that does not match as a
// whole. A score of 0 and no positions when none matches. Characters before `pattern_start` are
// not used.
FuzzyScore any_score(std::u16string_view pattern, std::u16string_view pattern_low,
                     std::size_t pattern_start, std::u16string_view word,
                     std::u16string_view word_low, std::size_t word_start);

} // namespace anvil::core
