#pragma once

#include "anvil/core/fuzzy_score.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::core {

// Filters and orders the suggestions of completion providers as VS Code's suggest widget does:
// `provideSuggestionItems` of `suggest.ts` orders what the providers returned, and
// `completionModel.ts` filters that by what has been typed since and orders what is left.
//
// Text is UTF-8. Positions and offsets count UTF-16 code units, as extensions do. Case is folded
// for ASCII letters only, so a non-ASCII letter does not match its other-case form.
//
// Not covered: the locality bonus of VS Code (`editor.suggest.localityBonus`, a distance to words
// near the cursor), which is off by default, and the checks that a suggestion's range is a single
// line that starts on the line of the request; a caller drops suggestions that fail them.

// The kind of a snippet in the numbering of `CompletionItemKind`.
inline constexpr int snippet_kind = 28;

// Where snippets go among the suggestions (`editor.snippetSuggestions`).
enum class SnippetOrder {
    // Among the others, by sort text.
    mixed,
    top,
    bottom,
};

struct SuggestionOptions {
    // Tolerate a typo of two neighboring characters (`editor.suggest.filterGraceful`).
    bool filter_graceful = true;
    // The first typed character must match at the start of a word
    // (`editor.suggest.matchOnWordStartOnly`).
    bool match_on_word_start_only = true;
    SnippetOrder snippets = SnippetOrder::mixed;
};

struct SuggestionItem {
    // What the list shows. A suggestion with an empty label is dropped.
    std::string label;
    // What the typed text is matched against instead of the label, when there is one. An empty
    // filter text is a filter text that nothing matches.
    std::optional<std::string> filter_text;
    // What the suggestions are ordered by; the label when empty.
    std::string sort_text;
    bool preselect = false;
    int kind = 0;
    // Where the text that the suggestion replaces starts on the line, in UTF-16 code units. The
    // text from there to the cursor is what is matched.
    std::size_t range_start = 0;
};

struct FilteredSuggestion {
    // The index of the suggestion in the list that the model was made from.
    std::size_t item = 0;
    // The score decides the order. The positions are those of the label that are highlighted.
    FuzzyScore score;
};

// The suggestions of one request, which get filtered again as the user types.
//
// Filtering by a longer text than the last time starts from the suggestions that were left,
// which also changes how equal scores are ordered: by their rank before.
class SuggestionModel {
public:
    // `request_cursor` is the offset of the cursor on its line when the suggestions were asked for.
    SuggestionModel(std::vector<SuggestionItem> items, std::size_t request_cursor,
                    SuggestionOptions options = {});

    // The suggestions left for the text of the line before the cursor, best first.
    const std::vector<FilteredSuggestion>& filter(std::string_view leading_line);

    // The index in the result of the suggestion that is selected at first: the first preselected
    // one among those with the best score, or the first.
    std::size_t preselected() const;

    const std::vector<SuggestionItem>& items() const {
        return items_;
    }

private:
    struct Prepared {
        std::size_t item = 0;
        std::u16string label;
        std::u16string label_low;
        std::optional<std::u16string> filter_text;
        std::u16string filter_text_low;
    };
    struct Entry {
        std::size_t prepared = 0;
        std::size_t idx = 0;
        FuzzyScore score;
    };

    std::vector<SuggestionItem> items_;
    std::size_t request_cursor_;
    SuggestionOptions options_;
    std::vector<Prepared> prepared_;
    std::vector<Entry> entries_;
    std::vector<FilteredSuggestion> result_;
    std::optional<std::u16string> last_line_;
    std::ptrdiff_t last_delta_ = 0;
};

// The suggestions that match the text of the line before the cursor, best first.
std::vector<FilteredSuggestion> filter_suggestions(std::vector<SuggestionItem> items,
                                                   std::size_t request_cursor,
                                                   std::string_view leading_line,
                                                   const SuggestionOptions& options = {});

} // namespace anvil::core
