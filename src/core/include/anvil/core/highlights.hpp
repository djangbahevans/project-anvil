#pragma once

#include "anvil/core/editor_settings.hpp"
#include "anvil/core/search.hpp"
#include "anvil/core/selection.hpp"
#include "anvil/core/text.hpp"

#include <cstddef>
#include <optional>
#include <vector>

// What the editor marks around the carets and selections, as VS Code's bracket matching, selection
// highlighter and textual occurrence highlighter do. Nothing here reads more of the text than the
// part it is asked about, so the cost of moving a caret does not grow with the document.
namespace anvil::core {

// How far beyond what is shown the other bracket of a pair is looked for, in bytes.
inline constexpr std::size_t bracket_search_distance = 64 * 1024;

// The offsets of the brackets to outline, in order: for every caret, those of the pair it touches,
// and with `MatchBrackets::always`, failing that, those of the pair around it. Brackets are those
// of Go to Bracket (see brackets.hpp), and where there is a `highlighter` those in strings,
// comments and regular expressions are left out. [begin, end) is the shown part of the text; a
// pair is found when both of its brackets, and its caret, are within `bracket_search_distance` of
// it. More than 100 selections get none.
std::vector<std::size_t> matched_brackets(const Text& text, std::size_t begin, std::size_t end,
                                          const std::vector<Selection>& selections,
                                          MatchBrackets mode,
                                          const Highlighter* highlighter = nullptr);

// The search for what the selection highlight marks, or nothing: the text of the primary selection
// when it is within one line, is more than spaces and tabs and at most 200 UTF-16 units long, and
// every other selection has the same text.
std::optional<Query> selection_highlight_query(const Text& text, const SelectionSet& selections,
                                               bool match_case, bool whole_word);

// The search for the occurrences of a word, or nothing: the word at the start of `selection`, when
// the selection does not reach beyond it and the word is under about 1000 bytes. Matches are whole
// words in the same case.
std::optional<Query> word_highlight_query(const Text& text, const Selection& selection);

} // namespace anvil::core
