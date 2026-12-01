#include "anvil/core/selection.hpp"

#include <numeric>

namespace anvil::core {

SelectionSet SelectionSet::from(std::vector<Selection> selections, std::size_t primary,
                                std::vector<std::uint64_t> ranks) {
    SelectionSet result;
    if (selections.empty()) {
        return result;
    }
    primary = std::min(primary, selections.size() - 1);
    const bool ranked = ranks.size() == selections.size();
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
