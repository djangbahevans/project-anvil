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

// A diagnostic with where it is marked now.
struct MarkedDiagnostic {
    DiagnosticMark mark;
    // As the source reported it; its range is in the text the source saw.
    Diagnostic diagnostic;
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

    // The diagnostics marked where [begin, end) is, the gravest first. A range with nothing in it,
    // such as a caret, is where a mark starts, ends or lies across.
    std::vector<MarkedDiagnostic> diagnostics_at(std::size_t begin, std::size_t end) const;

private:
    struct Group {
        std::string reporter;
        std::string owner;
        std::uint64_t revision = 0;
        std::vector<DiagnosticMark> marks;
        // What each mark is of, in the same order.
        std::vector<Diagnostic> diagnostics;
    };
    std::vector<Group> groups_;
};

// The mark of a diagnostic in `text`.
DiagnosticMark mark_of(const Diagnostic& diagnostic, const Text& text);

// Where a range that was [begin, end) is after `change` replaced bytes of the text: VS Code's
// `nodeAcceptEdit`, for a range that takes in what is typed at its edges when it `grows` and leaves
// it outside otherwise.
std::pair<std::size_t, std::size_t> follow_range(std::size_t begin, std::size_t end,
                                                 const TextChange& change, bool grows = false);

} // namespace anvil::core
