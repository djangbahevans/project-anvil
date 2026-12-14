#include "anvil/core/snippet_session.hpp"

#include "anvil/core/diagnostic_marks.hpp"

#include <algorithm>
#include <map>
#include <tuple>

namespace anvil::core {
namespace {

// The changes of several edits as VS Code's text model undoes and redoes them: those that overlap
// or touch are one, which decides where a place inside them ends up. Only the lengths of the texts
// are right.
std::vector<TextChange> merged(const std::vector<TextChange>& changes) {
    // Stretches of the text as it is after the changes so far, in order, none touching another.
    struct Stretch {
        std::size_t start = 0;
        std::size_t removed = 0;
        std::size_t inserted = 0;
    };
    std::vector<Stretch> stretches;
    for (const TextChange& change : changes) {
        const std::size_t end = change.offset + change.removed_bytes;
        const auto first = std::ranges::find_if(stretches, [&](const Stretch& stretch) {
            return stretch.start + stretch.inserted >= change.offset;
        });
        const auto last = std::find_if(first, stretches.end(),
                                       [&](const Stretch& stretch) { return stretch.start > end; });
        std::size_t from = change.offset;
        std::size_t to = end;
        std::size_t removed = 0;
        std::size_t inserted = 0;
        for (auto stretch = first; stretch != last; ++stretch) {
            from = std::min(from, stretch->start);
            to = std::max(to, stretch->start + stretch->inserted);
            removed += stretch->removed;
            inserted += stretch->inserted;
        }
        const Stretch joined{from, to - from - inserted + removed,
                             to - from - change.removed_bytes + change.text.size()};
        for (auto after = stretches.erase(first, last); after != stretches.end(); ++after) {
            after->start = after->start - change.removed_bytes + change.text.size();
        }
        stretches.insert(std::ranges::find_if(
                             stretches, [&](const Stretch& other) { return other.start > from; }),
                         joined);
    }

    // From the end of the text to its start, so that each leaves the offsets before it valid.
    std::vector<TextChange> result(stretches.size());
    std::size_t removed = 0;
    std::size_t inserted = 0;
    for (std::size_t i = 0; i < stretches.size(); ++i) {
        const Stretch& stretch = stretches[i];
        TextChange& change = result[stretches.size() - 1 - i];
        change.offset = stretch.start + removed - inserted;
        change.removed_bytes = stretch.removed;
        change.text.assign(stretch.inserted, ' ');
        removed += stretch.removed;
        inserted += stretch.inserted;
    }
    return result;
}

} // namespace

SnippetSession::SnippetSession(const std::vector<std::vector<SnippetPlaceholder>>& snippets) {
    for (const std::vector<SnippetPlaceholder>& placeholders : snippets) {
        Copy copy;
        std::map<std::uint64_t, std::vector<std::size_t>> groups;
        for (const SnippetPlaceholder& placeholder : placeholders) {
            groups[placeholder.index].push_back(copy.stops.size());
            copy.stops.push_back({.index = placeholder.index,
                                  .begin = placeholder.begin,
                                  .end = placeholder.end,
                                  .enclosing = placeholder.enclosing,
                                  .had_text = placeholder.begin != placeholder.end,
                                  .choices = placeholder.choices});
        }
        for (auto& [index, group] : groups) {
            if (index != 0) {
                copy.groups.push_back(std::move(group));
            }
        }
        if (const auto final_stop = groups.find(0); final_stop != groups.end()) {
            copy.groups.push_back(std::move(final_stop->second));
        }
        copies_.push_back(std::move(copy));
    }
}

void SnippetSession::move(Copy& copy, bool forward, std::vector<Selection>& selections) {
    bool may_skip = false;
    if (forward && (!copy.current || *copy.current + 1 < copy.groups.size())) {
        copy.current = copy.current ? *copy.current + 1 : 0;
        may_skip = true;
    } else if (!forward && copy.current && *copy.current > 0) {
        --*copy.current;
        may_skip = true;
    }
    if (!copy.current) {
        return;
    }

    for (Stop& stop : copy.stops) {
        stop.grows = false;
    }
    std::vector<Selection> selected;
    for (const std::size_t position : copy.groups[*copy.current]) {
        const Stop& stop = copy.stops[position];
        selected.push_back({stop.begin, stop.end});
        bool deleted = false;
        for (std::optional<std::size_t> at = position; at; at = copy.stops[*at].enclosing) {
            Stop& around = copy.stops[*at];
            deleted = deleted || (around.had_text && around.begin == around.end);
            // The final tab stop never grows.
            around.grows = around.index != 0;
        }
        may_skip = may_skip && deleted;
    }
    if (may_skip) {
        move(copy, forward, selections);
        return;
    }
    selections.insert(selections.end(), selected.begin(), selected.end());
}

std::vector<Selection> SnippetSession::move(bool forward) {
    std::vector<Selection> selections;
    for (Copy& copy : copies_) {
        move(copy, forward, selections);
    }
    return selections;
}

bool SnippetSession::at_first() const {
    return !copies_.front().current || *copies_.front().current == 0;
}

bool SnippetSession::at_last() const {
    const Copy& copy = copies_.front();
    return copy.current && *copy.current + 1 == copy.groups.size();
}

std::optional<SnippetSession::Choice> SnippetSession::choice() const {
    const Copy& first = copies_.front();
    if (!first.current) {
        return std::nullopt;
    }
    Choice result;
    for (const std::size_t position : first.groups[*first.current]) {
        if (!first.stops[position].choices.empty()) {
            result.options = first.stops[position].choices;
            break;
        }
    }
    if (result.options.empty()) {
        return std::nullopt;
    }
    for (const Copy& copy : copies_) {
        for (const std::size_t position : copy.groups[*copy.current]) {
            const Stop& stop = copy.stops[position];
            result.ranges.push_back({stop.begin, stop.end});
        }
    }
    return result;
}

void SnippetSession::follow(const DocumentChange& change) {
    const std::vector<TextChange> changes =
        change.several_edits ? merged(change.changes) : change.changes;
    for (const TextChange& one : changes) {
        for (Copy& copy : copies_) {
            for (Stop& stop : copy.stops) {
                std::tie(stop.begin, stop.end) =
                    follow_range(stop.begin, stop.end, one, stop.grows);
            }
        }
    }
}

void SnippetSession::shift(const std::function<std::size_t(std::size_t)>& moved) {
    for (Copy& copy : copies_) {
        for (Stop& stop : copy.stops) {
            stop.begin = moved(stop.begin);
            stop.end = moved(stop.end);
        }
    }
}

bool SnippetSession::contains(const SelectionSet& selections) const {
    const std::vector<Selection>& all = selections.all();
    if (all.size() < copies_.size()) {
        return false;
    }
    const auto holds = [](const Place& place, const Selection& selection) {
        return place.begin <= selection.start() && selection.end() <= place.end;
    };
    const auto before = [](const Place& a, const Place& b) {
        return std::tie(a.begin, a.end) < std::tie(b.begin, b.end);
    };
    // The places of a tab stop in a copy, in the order of the text.
    const auto places_of = [&](const Copy& copy, const std::vector<std::size_t>& group) {
        std::vector<Place> places;
        for (const std::size_t position : group) {
            places.push_back({copy.stops[position].begin, copy.stops[position].end});
        }
        std::ranges::sort(places, before);
        return places;
    };

    const Copy& first = copies_.front();
    for (std::size_t group = 0; group < first.groups.size(); ++group) {
        if (first.stops[first.groups[group].front()].index == 0) {
            continue;
        }
        const Place leading = places_of(first, first.groups[group]).front();
        if (std::ranges::none_of(
                all, [&](const Selection& selection) { return holds(leading, selection); })) {
            continue;
        }
        std::vector<Place> places;
        for (const Copy& copy : copies_) {
            const std::vector<Place> own = places_of(copy, copy.groups[group]);
            places.insert(places.end(), own.begin(), own.end());
        }
        std::ranges::sort(places, before);
        if (places.size() == all.size() && std::ranges::equal(places, all, holds)) {
            return true;
        }
    }
    return false;
}

std::vector<SnippetSession::Place> SnippetSession::places() const {
    std::vector<Place> places;
    for (const Copy& copy : copies_) {
        for (const Stop& stop : copy.stops) {
            places.push_back({stop.begin, stop.end, stop.index == 0});
        }
    }
    return places;
}

} // namespace anvil::core
