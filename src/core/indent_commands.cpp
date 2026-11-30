// Tab, Indent Line and Outdent Line, ported from VS Code's `TabOperation` and `ShiftCommand`.
// `tests/core/data/edit_cases.json` records VS Code's results for a language without indentation
// rules; what the rules give a blank line is in indent_rules.cpp.

#include "anvil/core/editing.hpp"
#include "anvil/core/visible_column.hpp"
#include "cursor_commands.hpp"

#include <functional>

namespace anvil::core {
namespace {

using namespace cursor_commands;

struct Levels {
    bool insert_spaces = true;
    std::size_t tab_size = 4;

    // The white space that reaches `column`, a multiple of the tab size.
    std::string to(std::size_t column) const {
        return insert_spaces ? std::string(column, ' ') : std::string(column / tab_size, '\t');
    }
};

bool is_blank(const std::string& line) {
    return line.find_first_not_of(" \t\v\f\r") == std::string::npos;
}

// Without tab stops a level is added before a line as it is, and one is taken off its start: up
// to the first tab, or as many characters as a level is wide.
Command shift_by_level(const Model& model, const Sel& selection, bool outdent, Levels indentation,
                       std::size_t first, std::size_t last) {
    Command command{.selection = selection, .tracked = selection};
    const std::string level = indentation.to(indentation.tab_size);
    for (std::size_t number = first; number <= last; ++number) {
        const std::string line = model.line(number);
        const std::size_t width = std::min(line.find_first_not_of(" \t"), line.size());
        if (outdent) {
            if (width == 0) {
                continue;
            }
            std::size_t taken = std::min(width, indentation.tab_size);
            if (const std::size_t tab = line.find('\t'); tab < taken) {
                taken = tab + 1;
            }
            command.ops.push_back({LineRange{{number, 1}, {number, taken + 1}}, ""});
        } else if (!line.empty() || first == last) {
            command.ops.push_back({LineRange{{number, 1}, {number, 1}}, level});
            if (number == first && !selection.empty() && selection.start().column == 1) {
                command.keep_start_column = true;
            }
        }
    }
    // On an empty line the caret goes after the level.
    command.inverse = !outdent && selection.empty() && model.line(first).empty();
    return command;
}

// Moves the leading white space of the lines of the selection to the next or the previous tab stop.
Command shift(const Model& model, const Sel& selection, bool outdent, Levels indentation,
              bool use_tab_stops) {
    const std::size_t first = selection.start().line;
    std::size_t last = selection.end().line;
    if (selection.end().column == 1 && first != last) {
        --last;
    }
    if (!use_tab_stops) {
        return shift_by_level(model, selection, outdent, indentation, first, last);
    }
    Command command{.selection = selection, .tracked = selection};
    for (std::size_t number = first; number <= last; ++number) {
        const std::string line = model.line(number);
        // An empty line is indented only when it is the one line asked for.
        if (!outdent && line.empty() && first != last) {
            continue;
        }
        const std::size_t text_at = line.find_first_not_of(" \t");
        const std::size_t width = text_at == std::string::npos ? line.size() : text_at;
        if (outdent && width == 0) {
            continue;
        }
        const std::size_t column = visible_column(line, width, indentation.tab_size);
        const std::size_t past = column % indentation.tab_size;
        const std::size_t target = !outdent ? column + indentation.tab_size - past
                                   : past   ? column - past
                                            : column - std::min(column, indentation.tab_size);
        command.ops.push_back(
            {LineRange{{number, 1}, {number, width + 1}}, indentation.to(target)});
        // A selection that begins in the indentation keeps beginning where it did.
        if (number == first && !selection.empty() && selection.start().column <= width + 1) {
            command.keep_start_column = true;
        }
    }
    // On a blank line the caret goes after the indentation.
    command.inverse = selection.empty() && is_blank(model.line(first)) && command.ops.size() == 1;
    return command;
}

Command replace(const Sel& selection, LineRange range, std::string text) {
    return {.selection = selection, .ops = {{range, std::move(text)}}, .inverse = true};
}

// What Tab does with one cursor.
Command tab_command(const Model& model, const Sel& selection, Levels indentation,
                    const std::function<std::string(std::size_t)>& blank_line, bool use_tab_stops) {
    const std::size_t number = selection.start().line;
    const std::string line = model.line(number);
    if (selection.empty() && is_blank(line)) {
        const std::string level = blank_line(number);
        if (!line.starts_with(level)) {
            return replace(selection, {{number, 1}, {number, model.max_column(number)}}, level);
        }
    }
    const bool whole_line = selection.start().column == 1 &&
                            selection.end().column == model.max_column(selection.end().line);
    if (!selection.empty() && (number != selection.end().line || whole_line)) {
        return shift(model, selection, false, indentation, use_tab_stops);
    }
    const std::size_t column =
        visible_column(line, selection.start().column - 1, indentation.tab_size);
    return replace(selection, {selection.start(), selection.end()},
                   indentation.insert_spaces
                       ? std::string(indentation.tab_size - column % indentation.tab_size, ' ')
                       : "\t");
}

} // namespace

EditOutcome EditController::tab(const TypingRules& rules) {
    const Model model(document_.text());
    const std::vector<Sel> cursors = cursors_of(model, document_.selections());
    const Levels indentation{rules.indentation.insert_spaces, rules.indentation.tab_size};
    std::vector<Command> commands;
    for (const Sel& cursor : cursors) {
        commands.push_back(tab_command(
            model, cursor, indentation,
            [&](std::size_t number) {
                return blank_line_indentation(rules.indent_context(document_.text()), number - 1);
            },
            use_tab_stops_));
        commands.back().auto_whitespace = rules.trim_auto_whitespace && cursor.empty();
    }
    Finished finished = finish(model, commands, cursors);
    if (finished.cancelled) {
        return {};
    }
    return apply_set(std::move(finished.edits),
                     SelectionSet::from(std::move(finished.selections), 0), EditKind::none, false,
                     std::move(finished.auto_whitespace));
}

EditOutcome EditController::shift_lines(bool outdent, bool insert_spaces) {
    const Model model(document_.text());
    const std::vector<Sel> cursors = cursors_of(model, document_.selections());
    std::vector<Command> commands;
    for (const Sel& cursor : cursors) {
        commands.push_back(
            shift(model, cursor, outdent, {insert_spaces, tab_size_}, use_tab_stops_));
    }
    return run_commands(model, commands, cursors);
}

EditOutcome EditController::indent_lines(bool insert_spaces) {
    return shift_lines(false, insert_spaces);
}

EditOutcome EditController::outdent_lines(bool insert_spaces) {
    return shift_lines(true, insert_spaces);
}

} // namespace anvil::core
