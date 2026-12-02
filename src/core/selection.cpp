#include "anvil/core/selection.hpp"

#include <numeric>

namespace anvil::core {
namespace {

// What `normalize` of VS Code's `CursorCollection` makes of cursors that touch, where `primary` is
// the one added last: the lower of the two merged in the order they were made stays; the selection
// of the pair has the direction of the one added last if that was merged away, else the stayer's;
// and the one added last becomes the stayer when it was merged away into another selection. When
// the two selections are the same, it becomes instead the cursor made before the merged away one,
// which can be another than the stayer.
struct Normalized {
    std::vector<Selection> selections;
    std::vector<std::uint64_t> ranks;
    std::vector<bool> merged;
    std::size_t primary = 0;
};

Normalized normalize(const std::vector<Selection>& selections, std::size_t primary,
                     const std::vector<std::uint64_t>& ranks) {
    std::vector<std::size_t> made(selections.size());
    std::iota(made.begin(), made.end(), std::size_t{0});
    std::ranges::stable_sort(made, {}, [&](std::size_t index) { return ranks[index]; });

    struct Cursor {
        std::size_t slot;
        std::size_t original;
        Selection selection;
        bool merged = false;
    };
    std::vector<Cursor> cursors;
    std::size_t last_added = 0;
    for (std::size_t slot = 0; slot < made.size(); ++slot) {
        cursors.push_back({slot, made[slot], selections[made[slot]]});
        if (made[slot] == primary) {
            last_added = slot;
        }
    }
    std::ranges::stable_sort(cursors, [](const Cursor& a, const Cursor& b) {
        return std::pair(a.selection.start(), a.selection.end()) <
               std::pair(b.selection.start(), b.selection.end());
    });

    for (std::size_t i = 0; i + 1 < cursors.size();) {
        const Selection current = cursors[i].selection;
        const Selection next = cursors[i + 1].selection;
        const bool merge = current.empty() || next.empty() ? next.start() <= current.end()
                                                           : next.start() < current.end();
        if (!merge) {
            ++i;
            continue;
        }
        const bool current_stays = cursors[i].slot < cursors[i + 1].slot;
        const std::size_t stayer = current_stays ? i : i + 1;
        const std::size_t goer = current_stays ? i + 1 : i;
        const std::size_t goer_slot = cursors[goer].slot;
        if (cursors[goer].selection != cursors[stayer].selection) {
            const std::size_t start = std::min(current.start(), next.start());
            const std::size_t end = std::max(current.end(), next.end());
            bool forward = !cursors[stayer].selection.reversed();
            if (goer_slot == last_added) {
                forward = !cursors[goer].selection.reversed();
                last_added = cursors[stayer].slot;
            }
            cursors[stayer].selection = forward ? Selection{start, end} : Selection{end, start};
            cursors[stayer].merged = true;
        }
        for (Cursor& cursor : cursors) {
            if (cursor.slot > goer_slot) {
                --cursor.slot;
            }
        }
        cursors.erase(cursors.begin() + static_cast<std::ptrdiff_t>(goer));
        if (last_added >= goer_slot) {
            --last_added;
        }
    }

    Normalized result;
    for (std::size_t i = 0; i < cursors.size(); ++i) {
        result.selections.push_back(cursors[i].selection);
        result.ranks.push_back(ranks[cursors[i].original]);
        result.merged.push_back(cursors[i].merged);
        if (cursors[i].slot == last_added) {
            result.primary = i;
        }
    }
    return result;
}

} // namespace

SelectionSet SelectionSet::from(std::vector<Selection> selections, std::size_t primary,
                                std::vector<std::uint64_t> ranks) {
    SelectionSet result;
    if (selections.empty()) {
        return result;
    }
    primary = std::min(primary, selections.size() - 1);
    const bool ranked = ranks.size() == selections.size();
    if (ranked) {
        Normalized normalized = normalize(selections, primary, ranks);
        result.selections_ = std::move(normalized.selections);
        result.ranks_ = std::move(normalized.ranks);
        result.merged_ = std::move(normalized.merged);
        result.primary_ = normalized.primary;
        return result;
    }
    std::vector<std::uint64_t> merged_ranks;

    std::vector<std::size_t> order(selections.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        return selections[a].start() < selections[b].start();
    });

    result.selections_.clear();
    bool group_has_primary = false;
    Selection group;
    std::uint64_t group_rank = 0;
    bool have_group = false;
    for (const std::size_t index : order) {
        const Selection& next = selections[index];
        const bool touches =
            have_group && (next.start() < group.end() ||
                           (next.start() == group.end() && (group.empty() || next.empty())));
        if (touches) {
            // The merged selection keeps the direction of the primary selection when it is part
            // of the merge, and otherwise that of the earlier selection.
            const bool reversed = index == primary ? next.reversed() : group.reversed();
            const std::size_t start = std::min(group.start(), next.start());
            const std::size_t end = std::max(group.end(), next.end());
            group = reversed ? Selection{end, start} : Selection{start, end};
            group_has_primary = group_has_primary || index == primary;
            if (ranked) {
                group_rank = std::min(group_rank, ranks[index]);
            }
            continue;
        }
        if (have_group) {
            if (group_has_primary) {
                result.primary_ = result.selections_.size();
            }
            result.selections_.push_back(group);
            merged_ranks.push_back(group_rank);
        }
        group = next;
        group_rank = ranked ? ranks[index] : 0;
        group_has_primary = index == primary;
        have_group = true;
    }
    if (group_has_primary) {
        result.primary_ = result.selections_.size();
    }
    result.selections_.push_back(group);
    if (ranked) {
        merged_ranks.push_back(group_rank);
        result.ranks_ = std::move(merged_ranks);
    }
    return result;
}

std::vector<std::uint64_t> SelectionSet::ranks() const {
    if (!ranks_.empty()) {
        return ranks_;
    }
    std::vector<std::uint64_t> by_position(selections_.size());
    std::iota(by_position.begin(), by_position.end(), std::uint64_t{0});
    return by_position;
}

SelectionSet SelectionSet::inheriting(const SelectionSet& before) const {
    if (!ranks_.empty()) {
        return *this;
    }
    SelectionSet result = *this;
    const std::vector<std::uint64_t> earlier = before.ranks();
    if (before.selections_.size() == selections_.size()) {
        result.ranks_ = earlier;
        return result;
    }
    // Both lists are ordered by position, so the selections that a new one covers are
    // consecutive.
    std::uint64_t next = earlier.empty() ? 0 : *std::ranges::max_element(earlier) + 1;
    result.ranks_.assign(selections_.size(), 0);
    std::vector<bool> covering(selections_.size(), false);
    std::size_t at = 0;
    for (std::size_t i = 0; i < before.selections_.size(); ++i) {
        const Selection& old = before.selections_[i];
        while (at < selections_.size() && selections_[at].end() < old.end()) {
            ++at;
        }
        if (at == selections_.size() || selections_[at].start() > old.start()) {
            continue;
        }
        result.ranks_[at] = covering[at] ? std::min(result.ranks_[at], earlier[i]) : earlier[i];
        covering[at] = true;
    }
    for (std::size_t i = 0; i < selections_.size(); ++i) {
        if (!covering[i]) {
            result.ranks_[i] = next++;
        }
    }
    return result;
}

} // namespace anvil::core
