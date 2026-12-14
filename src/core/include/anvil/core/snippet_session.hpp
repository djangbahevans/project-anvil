#pragma once

#include "anvil/core/document.hpp"
#include "anvil/core/snippet.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace anvil::core {

// The tab stops of the snippets that one insertion put in, one snippet for each cursor, and the
// one that each is at: VS Code's `SnippetSession` and `OneSnippet` (`snippetSession.ts`).
class SnippetSession {
public:
    // A place of a tab stop, as byte offsets in the text.
    struct Place {
        std::size_t begin = 0;
        std::size_t end = 0;
        bool final_stop = false;

        bool operator==(const Place&) const = default;
    };

    // `snippets` are the placeholders of every cursor's copy, with their offsets in the text, the
    // primary cursor's first. Each copy has the same tab stops, at least one.
    explicit SnippetSession(const std::vector<std::vector<SnippetPlaceholder>>& snippets);

    // Moves every copy to its next or previous tab stop, passing over one whose text has been
    // deleted, and returns the selections of the stops arrived at, the primary one first. At the
    // first or last stop, returns the selections of that one.
    std::vector<Selection> move(bool forward);
    // Where the primary cursor's copy is.
    bool at_first() const;
    bool at_last() const;

    struct Choice {
        std::vector<std::string> options;
        std::vector<Selection> ranges;

        bool operator==(const Choice&) const = default;
    };

    // The current group of the primary copy supplies the options; ranges include every mirror
    // in every copy, with the primary copy first.
    std::optional<Choice> choice() const;

    // Takes every place along with a change of the document. The places of the current tab stop,
    // and those around them, grow when text is typed at their edges; the others do not.
    void follow(const DocumentChange& change);
    // Moves every offset as `moved` says.
    void shift(const std::function<std::size_t(std::size_t)>& moved);
    // Whether the selections are still inside the places of one tab stop, one in each.
    bool contains(const SelectionSet& selections) const;
    // Every place, for painting.
    std::vector<Place> places() const;

private:
    struct Stop {
        std::uint64_t index = 0;
        std::size_t begin = 0;
        std::size_t end = 0;
        std::optional<std::size_t> enclosing;
        // Whether the stop had text when it was put in, so that an empty one has been deleted.
        bool had_text = false;
        bool grows = false;
        std::vector<std::string> choices = {};
    };
    struct Copy {
        std::vector<Stop> stops;
        // The positions in `stops` of the places of each tab stop, in the order of the moves.
        std::vector<std::vector<std::size_t>> groups;
        // The group that is selected; none before the first move.
        std::optional<std::size_t> current;
    };

    static void move(Copy& copy, bool forward, std::vector<Selection>& selections);

    std::vector<Copy> copies_;
};

} // namespace anvil::core
