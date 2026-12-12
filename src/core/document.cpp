#include "anvil/core/document.hpp"

#include <algorithm>
#include <format>
#include <iterator>

namespace anvil::core {
namespace {

enum class Affinity {
    before,
    after,
};

using Signed = std::ptrdiff_t;

Error invalid(std::string message) {
    return Error{ErrorCode::invalid_argument, std::move(message)};
}

Signed to_signed(std::size_t value) {
    return static_cast<Signed>(value);
}

std::size_t offset_units(const Text& text, std::size_t offset, std::size_t line_break_extra) {
    return text.utf16_offset(offset) +
           (line_break_extra == 0 ? 0 : text.position_at(offset).line * line_break_extra);
}

// Maps offsets of the text before a batch of edits to offsets of the text after it. The edits
// must be sorted and must not overlap.
class OffsetMapper {
public:
    template <class Replacement>
    OffsetMapper(const Text& before, const std::vector<Replacement>& edits,
                 std::size_t line_break_extra) {
        starts_.reserve(edits.size());
        ends_.reserve(edits.size());
        inserted_.reserve(edits.size());
        prefix_shift_.reserve(edits.size() + 1);
        Signed shift = 0;
        prefix_shift_.push_back(0);
        for (const auto& edit : edits) {
            starts_.push_back(offset_units(before, edit.start, line_break_extra));
            ends_.push_back(offset_units(before, edit.end, line_break_extra));
            inserted_.push_back(edit.text.utf16_length() +
                                (edit.text.line_count() - 1) * line_break_extra);
            shift += to_signed(inserted_.back()) - to_signed(ends_.back() - starts_.back());
            prefix_shift_.push_back(shift);
        }
    }

    // VS Code keeps markers in the common UTF-16 length of a replacement at their old offsets.
    // At the common length's end, a shrinking replacement keeps both affinities in place.
    std::size_t map(std::size_t offset, Affinity affinity) const {
        std::size_t i = static_cast<std::size_t>(
            std::upper_bound(starts_.begin(), starts_.end(), offset) - starts_.begin());
        // A touching edit can collapse an endpoint onto an earlier replacement's edge. Follow
        // those edits in application order before using the cumulative shift of earlier edits.
        while (i > 0) {
            --i;
            if (ends_[i] < offset) {
                return static_cast<std::size_t>(to_signed(offset) + prefix_shift_[i + 1]);
            }
            const std::size_t removed = ends_[i] - starts_[i];
            if (removed == 0) {
                if (affinity == Affinity::after) {
                    offset += inserted_[i];
                }
                continue;
            }
            const std::size_t relative = offset - starts_[i];
            const std::size_t common = std::min(removed, inserted_[i]);
            if (relative == 0 || relative < common ||
                (relative == common && (removed > inserted_[i] || affinity == Affinity::before))) {
                continue;
            }
            offset = starts_[i] + inserted_[i];
        }
        return offset;
    }

private:
    std::vector<std::size_t> starts_;
    std::vector<std::size_t> ends_;
    std::vector<std::size_t> inserted_;
    std::vector<Signed> prefix_shift_;
};

std::size_t byte_offset(const Text& text, std::size_t units, std::size_t line_break_extra) {
    std::size_t line = 0;
    std::size_t end = text.line_count();
    while (line + 1 < end) {
        const std::size_t middle = line + (end - line) / 2;
        const std::size_t line_units =
            text.utf16_offset(text.line_start(middle)) + middle * line_break_extra;
        if (line_units <= units) {
            line = middle;
        } else {
            end = middle;
        }
    }
    return text.offset_at(
        {line, units - text.utf16_offset(text.line_start(line)) - line * line_break_extra});
}

SelectionSet map_selections(const SelectionSet& selections, const OffsetMapper& mapper,
                            const Text& before, const Text& after, std::size_t line_break_extra) {
    std::vector<Selection> mapped;
    mapped.reserve(selections.all().size());
    for (const Selection& selection : selections.all()) {
        const std::size_t start =
            byte_offset(after,
                        mapper.map(offset_units(before, selection.start(), line_break_extra),
                                   selection.empty() ? Affinity::after : Affinity::before),
                        line_break_extra);
        const std::size_t end = byte_offset(
            after,
            mapper.map(offset_units(before, selection.end(), line_break_extra), Affinity::after),
            line_break_extra);
        mapped.push_back(selection.reversed() ? Selection{end, start} : Selection{start, end});
    }
    return SelectionSet::from(std::move(mapped), selections.primary_index(), selections.ranks());
}

std::optional<Error> check_selections(const Text& text, const SelectionSet& selections) {
    for (const Selection& selection : selections.all()) {
        for (const std::size_t offset : {selection.anchor, selection.active}) {
            if (offset > text.size() || !text.is_char_boundary(offset)) {
                return invalid(std::format(
                    "selection offset {} is outside the text or inside a character", offset));
            }
        }
    }
    return std::nullopt;
}

} // namespace

Document::Document(Text text, LineEnding line_ending, bool bom)
    : buffer_(std::move(text)), line_ending_(line_ending), bom_(bom) {}

std::expected<Document, Error> Document::from_file_bytes(std::string_view bytes) {
    auto file = decode_file(bytes);
    if (!file) {
        return std::unexpected(std::move(file.error()));
    }
    Document document(std::move(file->text), file->line_ending, file->has_bom);
    document.record_file_content(bytes);
    return document;
}

// FNV-1a. What it tells apart is one state of a file from the next, not contents made to collide.
Document::FileContent Document::describe_file(std::string_view bytes) {
    std::uint64_t hash = 0xcbf29ce484222325;
    for (const char byte : bytes) {
        hash = (hash ^ static_cast<unsigned char>(byte)) * 0x100000001b3;
    }
    return {bytes.size(), hash};
}

const Indentation& Document::resolve_indentation(Indentation defaults, bool detect) {
    const IndentationAsked asked{defaults, detect};
    if (indentation_asked_ != asked) {
        indentation_asked_ = asked;
        indentation_ = detect ? guess_indentation(text(), defaults) : defaults;
    }
    return indentation_;
}

void Document::record_file_content(std::string_view bytes) {
    file_content_ = describe_file(bytes);
}

bool Document::matches_file(std::string_view bytes) const {
    return file_content_ == describe_file(bytes);
}

bool Document::file_conflicts_with(std::string_view bytes) const {
    return file_content_ && !matches_file(bytes) && bytes != to_file_bytes();
}

std::string Document::to_file_bytes() const {
    return encode_file(text(), line_ending_, bom_);
}

std::uint64_t Document::current_step_id() const {
    return undo_.empty() ? dropped_step_id_ : undo_.back().id;
}

void Document::set_undo_limit(std::size_t groups) {
    undo_limit_ = groups;
    drop_groups_over_the_limit();
}

void Document::drop_groups_over_the_limit() {
    while (undo_groups_ > undo_limit_) {
        const std::uint64_t group = undo_.front().group;
        while (!undo_.empty() && undo_.front().group == group) {
            dropped_step_id_ = undo_.front().id;
            undo_.pop_front();
        }
        --undo_groups_;
    }
}

bool Document::is_dirty() const {
    return current_step_id() != saved_step_id_;
}

void Document::mark_saved() {
    saved_step_id_ = current_step_id();
    sealed_ = true;
}

std::expected<void, Error> Document::set_selections(SelectionSet selections) {
    if (auto error = check_selections(text(), selections)) {
        return std::unexpected(std::move(*error));
    }
    selections_ = selections.inheriting(selections_);
    return {};
}

std::size_t Document::extension_offset(std::size_t offset) const {
    offset = std::min(offset, text().size());
    const std::size_t line = text().position_at(offset).line;
    return text().utf16_offset(offset) + line * (line_ending_width(line_ending_) - 1);
}

std::expected<std::vector<TextChange>, Error>
Document::apply_replacements(const std::vector<Replacement>& replacements) {
    const Text before = buffer_.snapshot();
    std::vector<TextChange> changes;
    changes.reserve(replacements.size());
    for (auto it = replacements.rbegin(); it != replacements.rend(); ++it) {
        auto change = buffer_.replace(it->start, it->end, it->text);
        if (!change) {
            buffer_.reset(before);
            return std::unexpected(std::move(change.error()));
        }
        changes.push_back(std::move(*change));
    }
    return changes;
}

std::expected<std::vector<Document::Replacement>, Error>
Document::to_replacements(std::span<const Edit> edits) const {
    std::vector<Replacement> forward;
    forward.reserve(edits.size());
    for (const Edit& edit : edits) {
        if (edit.start > edit.end || edit.end > text().size()) {
            return std::unexpected(
                invalid(std::format("edit range [{}, {}) is invalid for text of {} bytes",
                                    edit.start, edit.end, text().size())));
        }
        if (!text().is_char_boundary(edit.start) || !text().is_char_boundary(edit.end)) {
            return std::unexpected(invalid("edit boundaries must fall between characters"));
        }
        auto replacement = Text::from_utf8(edit.text);
        if (!replacement) {
            return std::unexpected(std::move(replacement.error()));
        }
        forward.push_back({edit.start, edit.end, std::move(*replacement)});
    }
    std::stable_sort(forward.begin(), forward.end(),
                     [](const Replacement& a, const Replacement& b) { return a.start < b.start; });
    for (std::size_t i = 1; i < forward.size(); ++i) {
        if (forward[i - 1].end > forward[i].start) {
            return std::unexpected(invalid("edits must not overlap"));
        }
    }
    return forward;
}

std::expected<void, Error> Document::validate_edits(std::span<const Edit> edits) const {
    auto replacements = to_replacements(edits);
    if (!replacements) {
        return std::unexpected(std::move(replacements.error()));
    }
    return {};
}

std::expected<DocumentChange, Error> Document::apply_edits(std::span<const Edit> edits,
                                                           EditOptions options) {
    auto converted = to_replacements(edits);
    if (!converted) {
        return std::unexpected(std::move(converted.error()));
    }
    std::vector<Replacement> forward = std::move(*converted);
    if (forward.empty()) {
        return DocumentChange{version_, ChangeCause::edit, {}};
    }

    // The inverse edits are described against the text after the edit: each replaces the text
    // that was inserted with the text that was removed.
    std::vector<Replacement> inverse;
    inverse.reserve(forward.size());
    Signed shift = 0;
    for (const Replacement& r : forward) {
        const std::size_t start = static_cast<std::size_t>(to_signed(r.start) + shift);
        inverse.push_back({start, start + r.text.size(), text().substr(r.start, r.end - r.start)});
        shift += to_signed(r.text.size()) - to_signed(r.end - r.start);
    }

    const SelectionSet selections_before = selections_;
    const Text before = text();
    auto changes = apply_replacements(forward);
    if (!changes) {
        return std::unexpected(std::move(changes.error()));
    }
    SelectionSet selections_after;
    if (options.selections_after) {
        if (auto error = check_selections(text(), *options.selections_after)) {
            std::vector<Replacement> revert = inverse;
            (void)apply_replacements(revert);
            return std::unexpected(std::move(*error));
        }
        selections_after = options.selections_after->inheriting(selections_);
    } else {
        const std::size_t line_break_extra = line_ending_width(line_ending_) - 1;
        const OffsetMapper mapper(before, forward, line_break_extra);
        selections_after = map_selections(selections_, mapper, before, text(), line_break_extra);
    }
    selections_ = selections_after;

    const bool join = options.join_previous && !undo_.empty() && !sealed_;
    Step step;
    step.id = next_step_id_++;
    step.group = join ? undo_.back().group : next_group_id_++;
    step.forward = std::move(forward);
    step.inverse = std::move(inverse);
    step.selections_before = selections_before;
    step.selections_after = selections_;
    undo_groups_ += join ? 0 : 1;
    undo_.push_back(std::move(step));
    drop_groups_over_the_limit();
    redo_.clear();
    sealed_ = false;

    ++version_;
    return DocumentChange{version_, ChangeCause::edit, std::move(*changes)};
}

std::expected<std::optional<DocumentChange>, Error> Document::undo() {
    return replay(true);
}

std::expected<std::optional<DocumentChange>, Error> Document::redo() {
    return replay(false);
}

std::expected<std::optional<DocumentChange>, Error> Document::replay(bool undoing) {
    std::deque<Step>& source = undoing ? undo_ : redo_;
    std::deque<Step>& destination = undoing ? redo_ : undo_;
    if (source.empty()) {
        return std::nullopt;
    }

    // Undoing walks a group from its latest step back to its first; redoing walks it forward.
    // Either way the steps pass to the other stack in the order they were replayed, which puts
    // the step to replay next on top.
    const std::uint64_t group = source.back().group;
    DocumentChange result;
    result.cause = undoing ? ChangeCause::undo : ChangeCause::redo;
    std::optional<SelectionSet> final_selections;
    std::size_t replayed = 0;
    while (!source.empty() && source.back().group == group) {
        Step step = std::move(source.back());
        source.pop_back();
        auto changes = apply_replacements(undoing ? step.inverse : step.forward);
        if (!changes) {
            source.push_back(std::move(step));
            return std::unexpected(std::move(changes.error()));
        }
        std::move(changes->begin(), changes->end(), std::back_inserter(result.changes));
        final_selections = undoing ? step.selections_before : step.selections_after;
        destination.push_back(std::move(step));
        ++replayed;
    }
    result.several_edits = replayed > 1;
    selections_ = *final_selections;
    if (undoing) {
        --undo_groups_;
    } else {
        ++undo_groups_;
        drop_groups_over_the_limit();
    }
    ++version_;
    result.version = version_;
    return result;
}

} // namespace anvil::core
