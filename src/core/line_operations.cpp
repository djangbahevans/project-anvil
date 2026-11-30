#include "anvil/core/editing.hpp"
#include "anvil/core/file_name_order.hpp"
#include "cursor_commands.hpp"

#include <algorithm>
#include <numeric>
#include <span>

namespace anvil::core {
namespace {

// The lines a selection works on: those it touches, except that a selection of several lines that
// ends at the start of a line does not touch that line.
struct Block {
    std::size_t first = 0;
    std::size_t last = 0;
    // The line of the end of the selection, whether or not it is touched.
    std::size_t end_line = 0;
    // The offsets that move with the block: its lines, and the start of the line after it when the
    // selection ends there.
    std::size_t lo = 0;
    std::size_t hi = 0;
};

Block block_of(const Text& text, const Selection& selection) {
    Block block;
    block.first = text.position_at(selection.start()).line;
    block.end_line = text.position_at(selection.end()).line;
    block.last = block.end_line;
    if (block.first < block.end_line && selection.end() == text.line_start(block.end_line)) {
        --block.last;
    }
    block.lo = text.line_start(block.first);
    block.hi = block.last == block.end_line ? text.line_end(block.last) : selection.end();
    return block;
}

// The text of the lines first to last, without the line break after the last.
std::string lines_text(const Text& text, std::size_t first, std::size_t last) {
    return text.slice(text.line_start(first), text.line_end(last) - text.line_start(first));
}

} // namespace

EditOutcome EditController::apply_line_edit(std::vector<Edit> edits,
                                            std::vector<Selection> selections,
                                            std::size_t primary) {
    SelectionSet after = SelectionSet::from(std::move(selections), primary);
    if (edits.empty()) {
        return adopt(std::move(after));
    }
    const SelectionSet before = document_.selections();
    auto change =
        edit_document(std::move(edits), EditOptions{.selections_after = std::move(after)});
    if (!change) {
        return {};
    }
    last_kind_ = EditKind::none;
    goal_column_.reset();
    follow_auto_closed(*change);
    check_auto_closed();
    return {std::move(*change), !(document_.selections() == before)};
}

EditOutcome EditController::move_lines(bool down) {
    const Text& text = document_.text();
    const std::vector<Selection>& selections = document_.selections().all();
    const std::size_t count = selections.size();
    const std::size_t line_count = text.line_count();

    struct Move {
        Block block;
        bool moves = false;
        // The lines that are swapped, which no other selection may swap.
        std::size_t region_first = 0;
        std::size_t region_last = 0;
        bool dropped = false;
    };
    std::vector<Move> moves(count);
    for (std::size_t i = 0; i < count; ++i) {
        Move& move = moves[i];
        move.block = block_of(text, selections[i]);
        move.moves = down ? move.block.end_line + 1 < line_count : move.block.first > 0;
        move.region_first = down ? move.block.first : move.block.first - (move.moves ? 1 : 0);
        move.region_last = down ? move.block.last + 1 : move.block.last;
    }
    for (std::size_t i = 0; i < count; ++i) {
        for (std::size_t j = i + 1; j < count; ++j) {
            if (moves[i].moves && moves[j].moves && moves[i].region_first <= moves[j].region_last &&
                moves[j].region_first <= moves[i].region_last) {
                moves[j].dropped = true;
            }
        }
    }

    struct Replaced {
        std::size_t start;
        std::size_t end;
    };
    std::vector<Edit> edits;
    std::vector<Replaced> replaced;
    std::vector<std::ptrdiff_t> shifts(count, 0);
    for (std::size_t i = 0; i < count; ++i) {
        const Move& move = moves[i];
        if (!move.moves || move.dropped) {
            continue;
        }
        const Block& block = move.block;
        const std::size_t other = down ? block.last + 1 : block.first - 1;
        const std::string other_line = lines_text(text, other, other);
        const std::string block_text = lines_text(text, block.first, block.last);
        const std::size_t start = text.line_start(move.region_first);
        const std::size_t end = text.line_end(move.region_last);
        const std::string swapped =
            down ? other_line + "\n" + block_text : block_text + "\n" + other_line;
        shifts[i] = static_cast<std::ptrdiff_t>(other_line.size() + 1) * (down ? 1 : -1);
        if (text.slice(start, end - start) != swapped) {
            edits.push_back({start, end, swapped});
        }
        replaced.push_back({start, end});
    }

    std::vector<Selection> after;
    std::size_t primary = 0;
    const auto shifted = [](std::size_t offset, std::ptrdiff_t shift) {
        return static_cast<std::size_t>(static_cast<std::ptrdiff_t>(offset) + shift);
    };
    for (std::size_t i = 0; i < count; ++i) {
        if (i == document_.selections().primary_index()) {
            primary = after.size();
        }
        if (moves[i].dropped) {
            continue;
        }
        Selection selection = selections[i];
        if (moves[i].moves) {
            selection = {shifted(selection.anchor, shifts[i]),
                         shifted(selection.active, shifts[i])};
        } else {
            // A selection that stays but sits in lines that another selection swaps goes to the
            // start of what was swapped.
            for (const Replaced& region : replaced) {
                for (std::size_t* offset : {&selection.anchor, &selection.active}) {
                    if (region.start < *offset && *offset < region.end) {
                        *offset = region.start;
                    }
                }
            }
        }
        after.push_back(selection);
    }
    primary = std::min(primary, after.size() - 1);
    return apply_line_edit(std::move(edits), std::move(after), primary);
}

EditOutcome EditController::copy_lines(bool down) {
    const Text& text = document_.text();
    const std::vector<Selection>& selections = document_.selections().all();
    const std::size_t count = selections.size();

    std::vector<Block> blocks;
    for (const Selection& selection : selections) {
        blocks.push_back(block_of(text, selection));
    }
    // Selections that touch the same line copy it once, for the first of them.
    std::vector<bool> copies(count, true);
    std::size_t copying = 0;
    for (std::size_t i = 1; i < count; ++i) {
        if (blocks[copying].end_line == blocks[i].first) {
            copies[i] = false;
        } else {
            copying = i;
        }
    }

    struct Insertion {
        std::size_t at;
        std::size_t length;
        std::size_t lo;
        std::size_t hi;
    };
    std::vector<Edit> edits;
    std::vector<Insertion> insertions;
    for (std::size_t i = 0; i < count; ++i) {
        if (!copies[i]) {
            continue;
        }
        const Block& block = blocks[i];
        const std::string source = lines_text(text, block.first, block.last);
        const std::size_t at = down ? block.lo : text.line_end(block.last);
        edits.push_back({at, at, down ? source + "\n" : "\n" + source});
        insertions.push_back({at, source.size() + 1, block.lo, block.hi});
    }

    // Offsets in the lines that were copied stay with the original text: they move with the
    // copy that goes above when copying down, and stay when it goes below. The others move with
    // the text before them.
    const auto mapped = [&](std::size_t offset) {
        std::size_t result = offset;
        for (const Insertion& insertion : insertions) {
            const bool owned = insertion.lo <= offset && offset <= insertion.hi;
            if (owned ? down : insertion.at < offset) {
                result += insertion.length;
            }
        }
        return result;
    };
    std::vector<Selection> after;
    for (const Selection& selection : selections) {
        after.push_back({mapped(selection.anchor), mapped(selection.active)});
    }
    return apply_line_edit(std::move(edits), std::move(after),
                           document_.selections().primary_index());
}

EditOutcome EditController::duplicate_selection() {
    const Text& text = document_.text();
    const std::vector<Selection>& selections = document_.selections().all();
    const std::size_t count = selections.size();

    struct Insertion {
        std::size_t at;
        std::size_t length;
        // For a line that a caret copies: the offsets of the line, which move with it.
        std::size_t lo;
        std::size_t hi;
        bool line;
    };
    std::vector<Edit> edits;
    std::vector<Insertion> insertions;
    for (const Selection& selection : selections) {
        if (selection.empty()) {
            const Block block = block_of(text, selection);
            const std::string source = lines_text(text, block.first, block.last);
            edits.push_back({block.lo, block.lo, source + "\n"});
            insertions.push_back({block.lo, source.size() + 1, block.lo, block.hi, true});
        } else {
            const std::string copy =
                text.slice(selection.start(), selection.end() - selection.start());
            edits.push_back({selection.end(), selection.end(), copy});
            insertions.push_back({selection.end(), copy.size(), 0, 0, false});
        }
    }

    // An offset moves with the text inserted before it, and with the line that a caret on it copies
    // above it.
    const auto mapped = [&](std::size_t offset) {
        std::size_t result = offset;
        for (const Insertion& insertion : insertions) {
            const bool owned = insertion.line && insertion.lo <= offset && offset <= insertion.hi;
            if (owned || insertion.at < offset) {
                result += insertion.length;
            }
        }
        return result;
    };
    std::vector<Selection> after;
    for (std::size_t i = 0; i < count; ++i) {
        const Selection& selection = selections[i];
        if (selection.empty()) {
            after.push_back(Selection::caret(mapped(selection.active)));
        } else {
            // The copy is what is selected afterwards: it follows the insertions before it, and
            // those at its place that come first in the order of the selections.
            std::size_t start = insertions[i].at;
            for (std::size_t j = 0; j < count; ++j) {
                if (insertions[j].at < insertions[i].at ||
                    (insertions[j].at == insertions[i].at && j < i)) {
                    start += insertions[j].length;
                }
            }
            after.push_back({start, start + insertions[i].length});
        }
    }
    return apply_line_edit(std::move(edits), std::move(after),
                           document_.selections().primary_index());
}

EditOutcome EditController::delete_lines() {
    const cursor_commands::Model model(document_.text());
    if (model.line_count() == 1 && model.max_column(1) == 1) {
        return {};
    }
    // The column is in UTF-16 units, since it goes to another line.
    struct Run {
        std::size_t first = 0;
        std::size_t last = 0;
        std::size_t column = 0;
    };
    std::vector<Run> runs;
    for (const cursor_commands::Sel& cursor :
         cursor_commands::cursors_of(model, document_.selections())) {
        std::size_t last = cursor.end().line;
        // A selection that ends at the start of a line leaves that line out.
        if (cursor.start().line < last && cursor.end().column == 1) {
            --last;
        }
        const std::size_t column = document_.text().position_at(model.offset(cursor.active)).column;
        runs.push_back({cursor.start().line, last, column});
    }
    std::ranges::stable_sort(runs, [](const Run& a, const Run& b) {
        return std::pair(a.first, a.last) < std::pair(b.first, b.last);
    });
    std::vector<Run> merged{runs.front()};
    for (const Run& run : std::span(runs).subspan(1)) {
        if (merged.back().last + 1 >= run.first) {
            merged.back().last = run.last;
        } else {
            merged.push_back(run);
        }
    }

    std::vector<Edit> edits;
    std::vector<Position> carets;
    std::size_t deleted = 0;
    for (const Run& run : merged) {
        std::size_t first = run.first;
        cursor_commands::Pos from{first, 1};
        cursor_commands::Pos to{run.last, model.max_column(run.last)};
        if (run.last < model.line_count()) {
            to = {run.last + 1, 1};
        } else if (first > 1) {
            // The last lines take the line break before them.
            --first;
            from = {first, model.max_column(first)};
        }
        edits.push_back({model.offset(from), model.offset(to), {}});
        carets.push_back({first - deleted - 1, run.column});
        deleted += run.last - run.first + 1;
    }
    return apply_placing(std::move(edits), [&carets](const Text& after) {
        std::vector<Selection> selections;
        for (const Position& caret : carets) {
            selections.push_back(Selection::caret(after.offset_at(caret)));
        }
        return selections;
    });
}

EditOutcome EditController::apply_placing(
    std::vector<Edit> edits,
    const std::function<std::vector<Selection>(const Text& after)>& selections) {
    Text after = document_.text();
    // From the end, so that the offsets of the edits before stay as they are.
    std::vector<Edit> ordered = edits;
    std::ranges::stable_sort(ordered, [](const Edit& a, const Edit& b) {
        return std::pair(a.start, a.end) > std::pair(b.start, b.end);
    });
    for (const Edit& edit : ordered) {
        auto replaced = after.replaced(edit.start, edit.end, edit.text);
        if (!replaced) {
            return {};
        }
        after = std::move(*replaced);
    }
    return apply_set(std::move(edits), SelectionSet::from(selections(after), 0), EditKind::none,
                     false);
}

EditOutcome EditController::insert_line_after(const TypingRules& rules) {
    return insert_line(true, rules);
}

EditOutcome EditController::insert_line_before(const TypingRules& rules) {
    return insert_line(false, rules);
}

EditOutcome EditController::insert_line(bool after, const TypingRules& rules) {
    const cursor_commands::Model model(document_.text());
    const std::vector<cursor_commands::Sel> cursors =
        cursor_commands::cursors_of(model, document_.selections());
    std::vector<cursor_commands::Command> commands;
    for (const cursor_commands::Sel& cursor : cursors) {
        std::size_t line = cursor.active.line;
        if (!after && line == 1) {
            commands.push_back({.selection = cursor,
                                .ops = {{{{1, 1}, {1, 1}}, "\n"}},
                                .inverse = true,
                                .caret = 0});
            continue;
        }
        if (!after) {
            --line;
        }
        const std::size_t end = model.offset({line, model.max_column(line)});
        const EnterEdit edit =
            enter_edit(rules.indent_context(document_.text()), Selection::caret(end));
        commands.push_back(
            {.selection = cursor,
             .ops = {{{model.position(edit.start), model.position(edit.end)}, edit.text}},
             .inverse = true,
             .caret = edit.caret,
             .auto_whitespace = rules.trim_auto_whitespace});
    }
    cursor_commands::Finished finished = cursor_commands::finish(model, commands, cursors);
    if (finished.cancelled) {
        return {};
    }
    return apply_set(std::move(finished.edits),
                     SelectionSet::from(std::move(finished.selections), 0), EditKind::none, false,
                     std::move(finished.auto_whitespace));
}

// VS Code's `JoinLinesAction`, whose columns are in UTF-16 units as VS Code's are: some are
// counted from the end of a line and land elsewhere in it.
EditOutcome EditController::join_lines() {
    using cursor_commands::Pos;
    using cursor_commands::Sel;
    const cursor_commands::Model model(document_.text());
    const Text& text = document_.text();
    const auto in_units = [&](Pos position) {
        return Pos{position.line, text.position_at(model.offset(position)).column + 1};
    };
    const auto length_of = [&text](std::size_t line) {
        return text.position_at(text.line_end(line - 1)).column;
    };
    std::vector<Sel> selections;
    for (const Sel& cursor : cursor_commands::cursors_of(model, document_.selections())) {
        selections.push_back({in_units(cursor.anchor), in_units(cursor.active)});
    }
    Sel primary = selections.front();
    const auto same = [](const Sel& a, const Sel& b) {
        return a.anchor == b.anchor && a.active == b.active;
    };
    std::ranges::stable_sort(selections, [](const Sel& a, const Sel& b) {
        return std::pair(a.start(), a.end()) < std::pair(b.start(), b.end());
    });
    // Selections whose lines meet join as one.
    std::vector<Sel> reduced;
    Sel previous = selections.front();
    for (const Sel& current : std::span(selections).subspan(1)) {
        const Sel together{previous.start(), current.end()};
        if (previous.empty()) {
            if (previous.end().line == current.start().line) {
                if (same(primary, previous)) {
                    primary = current;
                }
                previous = current;
            } else if (current.start().line > previous.end().line + 1) {
                reduced.push_back(previous);
                previous = current;
            } else {
                previous = together;
            }
        } else if (current.start().line > previous.end().line) {
            reduced.push_back(previous);
            previous = current;
        } else {
            previous = together;
        }
    }
    reduced.push_back(previous);

    std::vector<Edit> edits;
    std::vector<std::pair<Pos, Pos>> after;
    std::pair<Pos, Pos> after_primary{primary.anchor, primary.active};
    std::size_t line_offset = 0;
    for (const Sel& selection : reduced) {
        const std::size_t first = selection.start().line;
        const bool one_line = selection.empty() || first == selection.end().line;
        const std::size_t last =
            one_line ? std::min(first + 1, model.line_count()) : selection.end().line;

        std::string joined = model.line(first);
        // How far the last joint is from the end of the line, in UTF-16 units.
        std::size_t from_end = 0;
        for (std::size_t number = first + 1; number <= last; ++number) {
            const std::string line = model.line(number);
            const std::size_t text_at = line.find_first_not_of(" \t");
            if (text_at == std::string::npos) {
                from_end = 0;
                continue;
            }
            bool space = !joined.empty();
            if (space && (joined.back() == ' ' || joined.back() == '\t')) {
                space = false;
                const std::size_t end = joined.find_last_not_of(" \t\v\f\r");
                joined.resize(end == std::string::npos ? 0 : end + 1);
                joined += ' ';
            }
            const std::string rest = line.substr(text_at);
            joined += (space ? " " : "") + rest;
            from_end = Text::from_utf8(rest)->utf16_length() + (space ? 1 : 0);
        }

        const Pos from{first, 1};
        const Pos to{last, length_of(last) + 1};
        if (from != to) {
            edits.push_back({text.line_start(first - 1), text.line_end(last - 1), joined});
            const std::size_t line = first - line_offset;
            const std::size_t joined_units = Text::from_utf8(joined)->utf16_length();
            std::pair<Pos, Pos> result;
            if (selection.empty()) {
                const Pos joint{line, joined_units - from_end + 1};
                result = {joint, joint};
            } else if (first == selection.end().line) {
                result = {{line, selection.start().column}, {line, selection.end().column}};
            } else {
                const std::size_t past =
                    length_of(selection.end().line) + 1 - selection.end().column;
                result = {{line, selection.start().column},
                          {line, joined_units >= past ? joined_units - past + 1 : 1}};
            }
            // The one that meets the primary cursor takes its place.
            if (from <= primary.end() && primary.start() <= to) {
                after_primary = result;
            } else {
                after.push_back(result);
            }
        }
        line_offset += to.line - from.line;
    }
    if (edits.empty()) {
        return {};
    }
    after.insert(after.begin(), after_primary);
    return apply_placing(std::move(edits), [&after](const Text& placed) {
        const auto at = [&placed](Pos position) {
            return placed.offset_at({position.line - 1, position.column - 1});
        };
        std::vector<Selection> result;
        for (const auto& [anchor, active] : after) {
            result.push_back({at(anchor), at(active)});
        }
        return result;
    });
}

EditOutcome EditController::sort_lines(bool descending) {
    using cursor_commands::Sel;
    const cursor_commands::Model model(document_.text());
    std::vector<Sel> cursors = cursor_commands::cursors_of(model, document_.selections());
    if (cursors.size() == 1 && cursors.front().anchor.line == cursors.front().active.line) {
        const std::size_t last = model.line_count();
        cursors = {Sel{{1, 1}, {last, model.max_column(last)}}};
    }
    struct Sorted {
        std::size_t first = 0;
        std::size_t last = 0;
    };
    std::vector<Edit> edits;
    std::vector<Sorted> taken;
    std::vector<Sel> kept;
    for (const Sel& cursor : cursors) {
        const std::size_t first = cursor.start().line;
        std::size_t last = cursor.end().line;
        if (cursor.end().column == 1) {
            --last;
        }
        if (first >= last) {
            return {};
        }
        std::vector<std::pair<std::u32string, std::string>> lines;
        for (std::size_t number = first; number <= last; ++number) {
            std::string line = model.line(number);
            std::u32string key = text_sort_key(line);
            lines.emplace_back(std::move(key), std::move(line));
        }
        std::vector<std::size_t> order(lines.size());
        std::iota(order.begin(), order.end(), 0);
        std::ranges::stable_sort(order, [&lines](std::size_t a, std::size_t b) {
            return lines[a].first < lines[b].first;
        });
        if (descending) {
            std::ranges::reverse(order);
        }
        std::string sorted;
        bool changes = false;
        for (std::size_t i = 0; i < order.size(); ++i) {
            sorted += (i ? "\n" : "") + lines[order[i]].second;
            changes = changes || lines[order[i]].second != lines[i].second;
        }
        // One selection with nothing to sort stops them all.
        if (!changes) {
            return {};
        }
        // A selection whose lines an earlier cursor sorts is dropped.
        if (std::ranges::any_of(taken, [&](const Sorted& other) {
                return first <= other.last && other.first <= last;
            })) {
            continue;
        }
        taken.push_back({first, last});
        kept.push_back(cursor);
        edits.push_back({model.offset({first, 1}), model.offset({last, model.max_column(last)}),
                         std::move(sorted)});
    }
    // Sorting leaves the text as long as it was, and a selection as far into it, counted in UTF-16
    // units as VS Code counts.
    const Text& before = document_.text();
    std::vector<std::pair<std::size_t, std::size_t>> units;
    for (const Sel& cursor : kept) {
        units.emplace_back(before.utf16_offset(model.offset(cursor.anchor)),
                           before.utf16_offset(model.offset(cursor.active)));
    }
    return apply_placing(std::move(edits), [&units](const Text& after) {
        const auto at = [&after](std::size_t unit) {
            std::size_t line = 0;
            std::size_t end = after.line_count();
            while (end - line > 1) {
                const std::size_t middle = line + (end - line) / 2;
                (after.utf16_offset(after.line_start(middle)) <= unit ? line : end) = middle;
            }
            return after.offset_at({line, unit - after.utf16_offset(after.line_start(line))});
        };
        std::vector<Selection> selections;
        for (const auto& [anchor, active] : units) {
            selections.push_back({at(anchor), at(active)});
        }
        return selections;
    });
}

} // namespace anvil::core
