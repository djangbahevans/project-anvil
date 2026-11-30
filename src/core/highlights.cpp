#include "anvil/core/highlights.hpp"

#include "anvil/core/brackets.hpp"
#include "anvil/core/editing.hpp"

#include <algorithm>
#include <string>

namespace anvil::core {
namespace {

constexpr std::size_t most_selections_with_brackets = 100;
constexpr std::size_t most_highlighted_units = 200;

} // namespace

std::vector<std::size_t> matched_brackets(const Text& text, std::size_t begin, std::size_t end,
                                          const std::vector<Selection>& selections,
                                          MatchBrackets mode) {
    std::vector<std::size_t> offsets;
    if (mode == MatchBrackets::never || selections.size() > most_selections_with_brackets) {
        return offsets;
    }
    const std::size_t from = begin - std::min(begin, bracket_search_distance);
    const std::size_t to =
        end + std::min(text.size() - std::min(end, text.size()), bracket_search_distance);
    std::vector<std::size_t> carets;
    for (const Selection& selection : selections) {
        if (selection.empty() && from <= selection.active && selection.active <= to) {
            carets.push_back(selection.active - from);
        }
    }
    if (carets.empty()) {
        return offsets;
    }
    const std::vector<BracketPair> pairs = bracket_pairs(text.slice(from, to - from));
    for (const std::size_t caret : carets) {
        const BracketPair* pair = touched_pair(pairs, caret);
        if (!pair && mode == MatchBrackets::always) {
            pair = enclosing_pair(pairs, caret);
        }
        if (pair) {
            offsets.push_back(from + pair->open);
            offsets.push_back(from + pair->close);
        }
    }
    std::ranges::sort(offsets);
    const auto repeated = std::ranges::unique(offsets);
    offsets.erase(repeated.begin(), repeated.end());
    return offsets;
}

std::optional<Query> selection_highlight_query(const Text& text, const SelectionSet& selections,
                                               bool match_case, bool whole_word) {
    const Selection primary = selections.primary();
    if (primary.empty() ||
        text.position_at(primary.start()).line != text.position_at(primary.end()).line ||
        text.utf16_offset(primary.end()) - text.utf16_offset(primary.start()) >
            most_highlighted_units) {
        return std::nullopt;
    }
    std::string selected = text.slice(primary.start(), primary.end() - primary.start());
    if (selected.find_first_not_of(" \t") == std::string::npos ||
        !selections_share_text(text, selections.all(), match_case)) {
        return std::nullopt;
    }
    return Query{
        .pattern = std::move(selected), .match_case = match_case, .whole_word = whole_word};
}

std::optional<Query> word_highlight_query(const Text& text, const Selection& selection) {
    const std::optional<Selection> word = word_at(text, selection.start());
    if (!word || selection.start() < word->start() || selection.end() > word->end()) {
        return std::nullopt;
    }
    return Query{.pattern = text.slice(word->start(), word->end() - word->start()),
                 .match_case = true,
                 .whole_word = true};
}

} // namespace anvil::core
