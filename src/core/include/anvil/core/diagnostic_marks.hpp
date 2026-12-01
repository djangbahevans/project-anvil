#pragma once

#include "anvil/core/diagnostics.hpp"
#include "anvil/core/document.hpp"
#include "anvil/core/text.hpp"

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace anvil::core {

// Where a diagnostic is marked in the text of an open document.
struct DiagnosticMark {
    // Byte offsets. A mark with nothing in it stands for one character.
    std::size_t begin = 0;
    std::size_t end = 0;
    DiagnosticSeverity severity = DiagnosticSeverity::error;
    bool unnecessary = false;
    bool deprecated = false;

    bool operator==(const DiagnosticMark&) const = default;
};

// The marks of the diagnostics of one open document. A source gives positions in the text it looked
// at; the marks are placed in the text as VS Code places them (markerDecorationsService.ts) and
// then move with its edits as VS Code's decorations do, until the source reports again.
class DiagnosticMarks {
public:
    // The most marks a document has; VS Code decorates no more.
    static constexpr std::size_t limit = 5000;

    // Takes the diagnostics that the store holds for the document, whose text is `text`. The marks
    // of an owner that has not reported since the last call stay where the edits moved them.
    void update(const std::vector<DiagnosticStore::Group>& groups, const Text& text);
    // Moves the marks through a change of the text.
    void follow(const DocumentChange& change);

    // The marks that touch [begin, end], those to be painted first: hints, then information,
    // warnings and errors.
    std::vector<DiagnosticMark> in(std::size_t begin, std::size_t end) const;
    bool empty() const;

private:
    struct Group {
        std::string reporter;
        std::string owner;
        std::uint64_t revision = 0;
        std::vector<DiagnosticMark> marks;
    };
    std::vector<Group> groups_;
};

// The mark of a diagnostic in `text`.
DiagnosticMark mark_of(const Diagnostic& diagnostic, const Text& text);

// Where a range that was [begin, end) is after `change` replaced bytes of the text: VS Code's
// `nodeAcceptEdit` for a range that does not grow when text is typed at its edges.
std::pair<std::size_t, std::size_t> follow_range(std::size_t begin, std::size_t end,
                                                 const TextChange& change);

} // namespace anvil::core
