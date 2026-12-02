#pragma once

#include "anvil/core/highlighter.hpp"
#include "anvil/core/text.hpp"

#include <cstddef>
#include <functional>
#include <string_view>
#include <vector>

namespace anvil::core {

// A matched pair of `()`, `[]` or `{}`, as the offsets of the two bracket characters.
struct BracketPair {
    std::size_t open = 0;
    std::size_t close = 0;

    bool operator==(const BracketPair&) const = default;
};

// Tells whether the bracket at an offset of the text is to be left out of the pairs.
using BracketFilter = std::function<bool(std::size_t offset)>;

// The lines that ignore_in_literals asks the highlighter about: those within `lines_around` of a
// line of `centers`, and at most `max_bracket_lines` of them; the brackets of the other lines
// count. Asking costs far more than reading, so what is asked about is what a caret can match.
inline constexpr std::size_t max_bracket_lines = 2000;
// How many lines around a caret the boxed brackets look at, and how many a command does.
inline constexpr std::size_t marked_bracket_lines = 150;
inline constexpr std::size_t command_bracket_lines = 1000;

// Leaves out the brackets that the highlighter shows in a string, a comment or a regular
// expression, as VS Code does (`ignoreBracketsInToken`), for the lines near `centers`, which are
// offsets of `text`. The offsets that the filter is asked about are those of a text that starts at
// `base` of `text`; `text` and `highlighter` outlive the filter.
BracketFilter ignore_in_literals(const Text& text, std::size_t base, const Highlighter& highlighter,
                                 std::vector<std::size_t> centers, std::size_t lines_around);

// The matched pairs of the text, ordered by their opening bracket (so that an enclosing pair comes
// before the pairs it contains). A closing bracket closes the nearest open bracket of its kind;
// the open brackets inside that one stay unmatched, and a closing bracket with no open bracket of
// its kind is ignored, as in VS Code's bracket pair parser. Every bracket counts unless `ignored`
// leaves it out.
std::vector<BracketPair> bracket_pairs(std::string_view text, const BracketFilter& ignored = {});

// The pair that a caret at `offset` touches, before or after one of its brackets, or null. Of two,
// the one whose touched bracket starts later. `pairs` are as bracket_pairs gives them.
const BracketPair* touched_pair(const std::vector<BracketPair>& pairs, std::size_t offset);

// The innermost pair around `offset`, or null.
const BracketPair* enclosing_pair(const std::vector<BracketPair>& pairs, std::size_t offset);

// The pair that a double click selects the content of: the one whose opening bracket ends at
// `offset`, else the one whose closing bracket starts there, as in VS Code's
// `_trySelectBracketContent`. `pairs` are as bracket_pairs gives them.
const BracketPair* pair_beside(const std::vector<BracketPair>& pairs, std::size_t offset);

// Where Go to Bracket moves a caret at `offset`, as in VS Code: to the other bracket of the pair
// that the caret touches (before or after a bracket), else to the closing bracket of the innermost
// pair around it, else to the next opening bracket or closing bracket that closes one, else
// nowhere (`offset` itself).
std::size_t jump_to_bracket(std::string_view text, std::size_t offset,
                            const BracketFilter& ignored = {});

} // namespace anvil::core
