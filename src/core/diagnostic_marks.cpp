#include "anvil/core/diagnostic_marks.hpp"

#include "anvil/core/editing.hpp"

#include <algorithm>

namespace anvil::core {
namespace {

// The offset of a position in the text, which can be past the end of its line or of the text. A
// position inside a character goes to the character's start, or with `round_up` past it.
std::size_t offset_of(const Text& text, Position position, bool round_up) {
    if (position.line >= text.line_count()) {
        return text.size();
    }
    const std::size_t offset = text.offset_at(position);
    const std::size_t column =
        text.utf16_offset(offset) - text.utf16_offset(text.line_start(position.line));
    if (!round_up || column >= position.column || offset >= text.line_end(position.line)) {
        return offset;
    }
    std::size_t next = offset + 1;
    while (next < text.size() && !text.is_char_boundary(next)) {
        ++next;
    }
    return next;
}

bool is_blank(char c) {
    return c == ' ' || c == '\t';
}

// How a position at the place of an edit moves.
enum class Moves { as_its_side, stays };

// Whether a position keeps its place when an edit happens at `at`.
bool before(std::size_t position, bool keeps_to_the_left, std::size_t at, Moves moves) {
    if (position != at) {
        return position < at;
    }
    return moves == Moves::stays || keeps_to_the_left;
}

} // namespace

DiagnosticMark mark_of(const Diagnostic& diagnostic, const Text& text) {
    Position start = diagnostic.range.start;
    Position stop = diagnostic.range.end;
    // A hint is a few dots at its start, and never more than a line.
    if (diagnostic.severity == DiagnosticSeverity::hint && !diagnostic.unnecessary &&
        !diagnostic.deprecated) {
        stop = {start.line, start.column + 2};
    }
    if (stop < start) {
        std::swap(start, stop);
    }
    DiagnosticMark mark{.begin = offset_of(text, start, false),
                        .end = offset_of(text, stop, true),
                        .severity = diagnostic.severity,
                        .unnecessary = diagnostic.unnecessary,
                        .deprecated = diagnostic.deprecated};
    const bool whole_line = diagnostic.range.end.column == end_of_line_column &&
                            diagnostic.range.start.column == 0 && start.line == stop.line;
    if (mark.begin != mark.end && !whole_line) {
        return mark;
    }

    const std::size_t line = text.position_at(mark.begin).line;
    const std::size_t line_begin = text.line_start(line);
    const std::string content = text.line(line);
    if (mark.begin == mark.end) {
        // An empty range takes the word it is in, unless it is at or behind the last character of
        // its line that is not blank.
        std::size_t last = content.size();
        while (last > 0 && is_blank(content[last - 1])) {
            --last;
        }
        const std::size_t limit = line_begin + (last > 0 ? last : content.size());
        if (limit != line_begin && mark.begin < limit) {
            if (const auto word = word_at(text, mark.begin)) {
                mark.begin = word->start();
                mark.end = word->end();
            }
        }
    } else {
        // A whole line is marked from its first character that is not blank.
        std::size_t first = 0;
        while (first < content.size() && is_blank(content[first])) {
            ++first;
        }
        if (line_begin + first < mark.end) {
            mark.begin = line_begin + first;
        }
    }
    return mark;
}

std::pair<std::size_t, std::size_t> follow_range(std::size_t begin, std::size_t end,
                                                 const TextChange& change, bool grows) {
    const std::size_t at = change.offset;
    const std::size_t removed = change.removed_bytes;
    const std::size_t inserted = change.text.size();
    const std::size_t common = std::min(removed, inserted);

    // A position that keeps to the left stays where it is when text is put at it.
    const auto follow = [&](std::size_t position, bool keeps_to_the_left) {
        if (before(position, keeps_to_the_left, at,
                   removed > 0 ? Moves::stays : Moves::as_its_side)) {
            return position;
        }
        if (common > 0 && before(position, keeps_to_the_left, at + common,
                                 removed > inserted ? Moves::stays : Moves::as_its_side)) {
            return position;
        }
        if (before(position, keeps_to_the_left, at + removed, Moves::as_its_side)) {
            return at + inserted;
        }
        return position - removed + inserted;
    };
    const std::size_t new_begin = follow(begin, grows);
    return {new_begin, std::max(new_begin, follow(end, !grows))};
}

void DiagnosticMarks::update(const std::vector<DiagnosticStore::Group>& groups, const Text& text) {
    std::vector<Group> next;
    std::size_t count = 0;
    for (const DiagnosticStore::Group& group : groups) {
        const auto kept = std::ranges::find_if(groups_, [&](const Group& known) {
            return known.revision == group.revision && known.owner == group.owner &&
                   known.reporter == group.reporter;
        });
        Group marked{group.reporter, group.owner, group.revision, {}, {}};
        if (kept != groups_.end()) {
            marked.marks = std::move(kept->marks);
            marked.diagnostics = std::move(kept->diagnostics);
        } else {
            for (const Diagnostic& diagnostic : *group.diagnostics) {
                if (count + marked.marks.size() >= limit) {
                    break;
                }
                marked.marks.push_back(mark_of(diagnostic, text));
                marked.diagnostics.push_back(diagnostic);
            }
        }
        count += marked.marks.size();
        next.push_back(std::move(marked));
    }
    groups_ = std::move(next);
}

void DiagnosticMarks::follow(const DocumentChange& change) {
    for (const TextChange& edit : change.changes) {
        for (Group& group : groups_) {
            for (DiagnosticMark& mark : group.marks) {
                std::tie(mark.begin, mark.end) = follow_range(mark.begin, mark.end, edit);
            }
        }
    }
}

std::vector<DiagnosticMark> DiagnosticMarks::in(std::size_t begin, std::size_t end) const {
    std::vector<DiagnosticMark> found;
    for (const Group& group : groups_) {
        for (const DiagnosticMark& mark : group.marks) {
            if (mark.begin <= end && mark.end >= begin) {
                found.push_back(mark);
            }
        }
    }
    // The severities are in the order from the gravest.
    std::ranges::stable_sort(found, [](const DiagnosticMark& a, const DiagnosticMark& b) {
        return a.severity > b.severity;
    });
    return found;
}

std::vector<MarkedDiagnostic> DiagnosticMarks::diagnostics_at(std::size_t begin,
                                                              std::size_t end) const {
    std::vector<MarkedDiagnostic> found;
    for (const Group& group : groups_) {
        for (std::size_t i = 0; i < group.marks.size(); ++i) {
            const DiagnosticMark& mark = group.marks[i];
            const bool covers = begin == end ? mark.begin <= begin && mark.end >= begin
                                             : mark.begin < end && mark.end > begin;
            if (covers) {
                found.push_back({mark, group.diagnostics[i]});
            }
        }
    }
    std::ranges::stable_sort(found, [](const MarkedDiagnostic& a, const MarkedDiagnostic& b) {
        return a.mark.severity < b.mark.severity;
    });
    return found;
}

bool DiagnosticMarks::empty() const {
    return std::ranges::all_of(groups_, [](const Group& group) { return group.marks.empty(); });
}

} // namespace anvil::core
