#include "anvil/core/save_participants.hpp"

#include <algorithm>
#include <utility>

namespace anvil::core {
namespace {

// Deletes the spaces and tabs at the ends of lines. `carets` are ordered; nothing before a caret
// on its line is deleted.
std::vector<Edit> trailing_whitespace(const Text& text, const std::vector<std::size_t>& carets) {
    std::vector<Edit> edits;
    auto caret = carets.begin();
    // Where the line begins and where what is not a space or a tab ends on it.
    std::size_t begin = 0;
    std::size_t content_end = 0;
    const auto end_line = [&](std::size_t end) {
        std::size_t from = content_end;
        for (; caret != carets.end() && *caret <= end; ++caret) {
            if (*caret >= begin) {
                from = std::max(from, *caret);
            }
        }
        if (from < end) {
            edits.push_back({from, end, {}});
        }
    };
    std::size_t offset = 0;
    for (std::string_view chunk = text.chunk_at(0); !chunk.empty(); chunk = text.chunk_at(offset)) {
        for (const char c : chunk) {
            if (c == '\n') {
                end_line(offset);
                begin = content_end = offset + 1;
            } else if (c != ' ' && c != '\t') {
                content_end = offset + 1;
            }
            ++offset;
        }
    }
    end_line(offset);
    return edits;
}

// A line break at the end, unless the last line is empty or has only spaces and tabs.
std::vector<Edit> final_newline(const Text& text) {
    const std::string last = text.line(text.line_count() - 1);
    if (last.find_first_not_of(" \t") == std::string::npos) {
        return {};
    }
    return {{text.size(), text.size(), "\n"}};
}

// Removes the empty lines at the end, after the line break of the last line that is not empty. A
// line of spaces is not empty. No line before `kept`, counted from zero, is removed.
std::vector<Edit> trimmed_final_newlines(const Text& text, std::size_t kept) {
    const std::size_t lines = text.line_count();
    if (lines == 1) {
        return {};
    }
    std::size_t first = lines;
    while (first > 0 && text.line_start(first - 1) == text.line_end(first - 1)) {
        --first;
    }
    first = std::max(first, kept);
    if (first >= lines || text.line_start(first) == text.size()) {
        return {};
    }
    return {{text.line_start(first), text.size(), {}}};
}

} // namespace

void prepare_for_save(Document& document, const SaveParticipants& participants, bool spare_carets,
                      const std::function<void(const DocumentChange&)>& changed) {
    bool join = false;
    const auto apply = [&](const std::vector<Edit>& edits) {
        if (edits.empty()) {
            return;
        }
        const Text before = document.text();
        Document preview(before);
        if (!preview.apply_edits(edits)) {
            return;
        }
        const auto kept_place = [&](std::size_t offset) {
            return preview.text().offset_at(before.position_at(offset));
        };
        std::vector<Selection> selections = document.selections().all();
        for (Selection& selection : selections) {
            selection = {kept_place(selection.anchor), kept_place(selection.active)};
        }
        auto change = document.apply_edits(
            edits, {.selections_after = SelectionSet::from(std::move(selections),
                                                           document.selections().primary_index()),
                    .join_previous = join});
        if (change) {
            join = true;
            changed(*change);
        }
    };
    const auto carets = [&] {
        std::vector<std::size_t> offsets;
        if (spare_carets) {
            for (const Selection& selection : document.selections().all()) {
                offsets.push_back(selection.active);
            }
            std::ranges::sort(offsets);
        }
        return offsets;
    };

    if (participants.trim_trailing_whitespace) {
        apply(trailing_whitespace(document.text(), carets()));
    }
    if (participants.insert_final_newline) {
        apply(final_newline(document.text()));
    }
    if (participants.trim_final_newlines) {
        const std::vector<std::size_t> offsets = carets();
        const std::size_t kept =
            offsets.empty() ? 0 : document.text().position_at(offsets.back()).line + 1;
        apply(trimmed_final_newlines(document.text(), kept));
    }
}

} // namespace anvil::core
