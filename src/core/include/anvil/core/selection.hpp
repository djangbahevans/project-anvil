#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace anvil::core {

// A selected range of text, as byte offsets on character boundaries. `anchor` is where the
// selection started and `active` is the end that moves, so the selection is reversed when the
// active end comes first. An empty selection is a caret.
struct Selection {
    std::size_t anchor = 0;
    std::size_t active = 0;

    static Selection caret(std::size_t offset) {
        return {offset, offset};
    }

    std::size_t start() const {
        return std::min(anchor, active);
    }
    std::size_t end() const {
        return std::max(anchor, active);
    }
    bool empty() const {
        return anchor == active;
    }
    bool reversed() const {
        return active < anchor;
    }

    bool operator==(const Selection&) const = default;
};

// One or more selections, one of them primary. The selections are ordered by position and do not
// overlap: overlapping selections, and a caret touching a selection, are merged.
//
// Every selection also has a rank, the order in which the selections were made, which moving them
// or editing the text does not change. Ranks decide which overlapping cursor commands survive
// and, when the primary selection goes, which one is primary next. They take no part in
// comparing sets.
class SelectionSet {
public:
    // A single caret at the start of the text.
    SelectionSet() : selections_{Selection{}} {}

    // Normalizes `selections`; `primary` indexes the given list. An empty list becomes a single
    // caret at offset zero. `ranks` gives the rank of each given selection, and a selection that
    // merges others has the lowest of theirs; without them the ranks are those of the set that
    // this one replaces, see `inheriting`.
    static SelectionSet from(std::vector<Selection> selections, std::size_t primary = 0,
                             std::vector<std::uint64_t> ranks = {});

    const std::vector<Selection>& all() const {
        return selections_;
    }
    const Selection& primary() const {
        return selections_[primary_];
    }
    std::size_t primary_index() const {
        return primary_;
    }

    // Whether the selection at `index` was made by merging selections that were not the same, as
    // VS Code's cursors are: what a selection of words or lines started with does not outlast it.
    bool merged(std::size_t index) const {
        return index < merged_.size() && merged_[index];
    }

    // The rank of each selection; the position when none was given.
    std::vector<std::uint64_t> ranks() const;

    // This set with the ranks that `before` gives to the selections that it holds or covers
    // (those of the selections that merged, the lowest), unless this one has ranks of its own.
    // A selection that covers none of them ranks after all of them.
    SelectionSet inheriting(const SelectionSet& before) const;

    bool operator==(const SelectionSet& other) const {
        return selections_ == other.selections_ && primary_ == other.primary_;
    }

private:
    std::vector<Selection> selections_;
    std::size_t primary_ = 0;
    std::vector<std::uint64_t> ranks_;
    std::vector<bool> merged_;
};

} // namespace anvil::core
