#pragma once

#include "anvil/core/document.hpp"
#include "anvil/core/snippet.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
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
    // With no direction, restores the current group without passing over collapsed places.
    std::vector<Selection> move(std::optional<bool> forward);

    // Replaces active occurrences after following the insertion edits. Snippets and their full
    // text lengths are in cursor order. Each snippet includes a final stop; variable resolution
    // can leave different groups at each occurrence. A different count leaves the session
    // unchanged.
    bool merge(const std::vector<std::vector<SnippetPlaceholder>>& snippets,
               std::span<const std::size_t> lengths);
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
    void shift(const std::function<std::size_t(std::size_t)>& moved);
    // Whether the selections are still inside the places of one tab stop, one in each.
    bool contains(const SelectionSet& selections) const;
    std::vector<Place> places() const;

private:
    struct Stop {
        std::uint64_t index = 0;
        std::size_t begin = 0;
        std::size_t end = 0;
        std::optional<std::size_t> enclosing;
        // Deletion skipping uses the snippet tree's text, independent of edits to tracked ranges.
        std::size_t template_length = 0;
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

    static void move(Copy& copy, std::optional<bool> forward, std::vector<Selection>& selections);

    std::vector<Copy> copies_;
};

} // namespace anvil::core
