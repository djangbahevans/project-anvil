#include "anvil/core/input_history.hpp"

#include <algorithm>

namespace anvil::core {

void InputHistory::add(std::string_view entry) {
    if (entry.empty()) {
        return;
    }
    // A copy, since `entry` may be one of the entries.
    std::string added(entry);
    std::erase(entries_, added);
    entries_.push_back(std::move(added));
    if (entries_.size() > limit) {
        entries_.erase(entries_.begin());
    }
}

std::optional<std::size_t> HistoryCursor::position(const InputHistory& history,
                                                   std::string_view shown) const {
    if (!entry_ || *entry_ != shown) {
        return std::nullopt;
    }
    const auto found = std::ranges::find(history.entries(), *entry_);
    if (found == history.entries().end()) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(found - history.entries().begin());
}

std::optional<std::string> HistoryCursor::previous(const InputHistory& history,
                                                   std::string_view shown) {
    const std::vector<std::string>& entries = history.entries();
    const std::optional<std::size_t> at = position(history, shown);
    std::size_t before = at.value_or(entries.size());
    while (before > 0 && entries[before - 1] == shown) {
        --before;
    }
    if (before == 0) {
        return std::nullopt;
    }
    if (!at) {
        draft_ = shown;
    }
    entry_ = entries[before - 1];
    return entry_;
}

std::optional<std::string> HistoryCursor::next(const InputHistory& history,
                                               std::string_view shown) {
    const std::optional<std::size_t> at = position(history, shown);
    if (!at) {
        return std::nullopt;
    }
    if (*at + 1 == history.entries().size()) {
        entry_.reset();
        return draft_;
    }
    entry_ = history.entries()[*at + 1];
    return entry_;
}

} // namespace anvil::core
