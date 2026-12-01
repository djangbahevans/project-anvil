#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::core {

// What was entered in a field: the most recent entries, each of them once, oldest first.
class InputHistory {
public:
    static constexpr std::size_t limit = 100;

    // Makes `entry` the most recent one, forgetting the oldest beyond the limit. An empty entry is
    // not one.
    void add(std::string_view entry);

    const std::vector<std::string>& entries() const {
        return entries_;
    }

private:
    std::vector<std::string> entries_;
};

// The place of one field in a history that other fields can share and add to. Stepping back
// starts at the newest entry that differs from what the field shows, and stepping forward past the
// newest one gives back what the field showed before. A field whose text is no longer the entry
// that was shown has left the history.
class HistoryCursor {
public:
    // The text to show for a step back or forward from a field that shows `shown`; none when
    // there is no step to take.
    std::optional<std::string> previous(const InputHistory& history, std::string_view shown);
    std::optional<std::string> next(const InputHistory& history, std::string_view shown);

    // Leaves the history, as after the field's text was entered.
    void reset() {
        entry_.reset();
    }

private:
    // The position of the entry that was shown, when the field still shows it.
    std::optional<std::size_t> position(const InputHistory& history, std::string_view shown) const;

    std::optional<std::string> entry_;
    std::string draft_;
};

} // namespace anvil::core
