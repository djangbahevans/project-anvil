#include "anvil/core/indent_guides.hpp"

#include <algorithm>
#include <optional>

namespace anvil::core {
namespace {

// The columns of the spaces and tabs that begin the line, or nothing for a line without text.
std::optional<std::size_t> indent_of(const Text& text, std::size_t line, std::size_t tab_size) {
    std::size_t columns = 0;
    std::size_t offset = text.line_start(line);
    for (std::string_view chunk = text.chunk_at(offset); !chunk.empty();
         chunk = text.chunk_at(offset)) {
        for (const char c : chunk) {
            if (c == ' ') {
                ++columns;
            } else if (c == '\t') {
                columns += tab_size - columns % tab_size;
            } else if (c == '\n' || c == '\r') {
                return std::nullopt;
            } else {
                return columns;
            }
        }
        offset += chunk.size();
    }
    return std::nullopt;
}

// The nearest line with text on one side of the blank lines being looked at. It is looked for once,
// and again only when it no longer is on that side of the line asked about.
struct Neighbor {
    bool looked = false;
    std::optional<std::size_t> line;
    std::optional<std::size_t> indent;

    void take(std::size_t found_line, std::size_t found_indent) {
        looked = true;
        line = found_line;
        indent = found_indent;
    }

    void find(const Text& text, std::size_t from, bool upwards, std::size_t tab_size) {
        looked = true;
        line.reset();
        indent.reset();
        const std::size_t count = text.line_count();
        for (std::size_t step = 1; step <= indent_guide_reach; ++step) {
            if (upwards ? step > from : from + step >= count) {
                return;
            }
            const std::size_t at = upwards ? from - step : from + step;
            if (const auto columns = indent_of(text, at, tab_size)) {
                line = at;
                indent = columns;
                return;
            }
        }
    }
};

// The guides of a blank line between lines indented `above` and `below` columns.
std::size_t blank_line_level(const std::optional<std::size_t>& above,
                             const std::optional<std::size_t>& below, std::size_t tab_size,
                             bool off_side) {
    if (!above || !below) {
        return 0;
    }
    if (*above < *below) {
        return 1 + *above / tab_size;
    }
    if (*above == *below || off_side) {
        return (*below + tab_size - 1) / tab_size;
    }
    return 1 + *below / tab_size;
}

} // namespace

std::vector<std::size_t> indent_guide_levels(const Text& text, std::size_t first, std::size_t last,
                                             std::size_t tab_size, bool off_side) {
    std::vector<std::size_t> levels;
    tab_size = std::max<std::size_t>(tab_size, 1);
    last = std::min(last, text.line_count() - 1);
    Neighbor above;
    Neighbor below;
    for (std::size_t line = first; line <= last; ++line) {
        if (const auto columns = indent_of(text, line, tab_size)) {
            above.take(line, *columns);
            levels.push_back((*columns + tab_size - 1) / tab_size);
            continue;
        }
        if (!above.looked) {
            above.find(text, line, true, tab_size);
        }
        if (!below.looked || (below.line && *below.line < line)) {
            below.find(text, line, false, tab_size);
        }
        levels.push_back(blank_line_level(above.indent, below.indent, tab_size, off_side));
    }
    return levels;
}

ActiveIndentGuide active_indent_guide(const Text& text, std::size_t line, std::size_t first_shown,
                                      std::size_t last_shown, std::size_t tab_size, bool off_side) {
    tab_size = std::max<std::size_t>(tab_size, 1);
    const std::size_t count = text.line_count();
    line = std::min(line, count - 1);

    // The level of each line on the way up and on the way down, with the lines with text around
    // the blank ones remembered for each way.
    Neighbor up_above;
    Neighbor up_below;
    Neighbor down_above;
    Neighbor down_below;
    const auto level_up = [&](std::size_t at) {
        if (const auto columns = indent_of(text, at, tab_size)) {
            up_below.take(at, *columns);
            return (*columns + tab_size - 1) / tab_size;
        }
        if (!up_above.looked || (up_above.line && *up_above.line >= at)) {
            up_above.find(text, at, true, tab_size);
        }
        if (!up_below.looked) {
            up_below.find(text, at, false, tab_size);
        }
        return blank_line_level(up_above.indent, up_below.indent, tab_size, off_side);
    };
    const auto level_down = [&](std::size_t at) {
        if (const auto columns = indent_of(text, at, tab_size)) {
            down_above.take(at, *columns);
            return (*columns + tab_size - 1) / tab_size;
        }
        if (!down_above.looked) {
            down_above.find(text, at, true, tab_size);
        }
        if (!down_below.looked || (down_below.line && *down_below.line < at)) {
            down_below.find(text, at, false, tab_size);
        }
        return blank_line_level(down_above.indent, down_below.indent, tab_size, off_side);
    };

    ActiveIndentGuide guide{line, line, 0};
    std::size_t own = 0;
    bool go_up = true;
    bool go_down = true;
    for (std::size_t distance = 0; (go_up || go_down) && distance <= indent_guide_reach;
         ++distance) {
        const bool has_up = distance <= line;
        const bool has_down = line + distance < count;
        if (distance > 1 && (!has_up || line - distance < first_shown)) {
            go_up = false;
        }
        if (distance > 1 && (!has_down || line + distance > last_shown)) {
            go_down = false;
        }
        std::optional<std::size_t> up;
        std::optional<std::size_t> down;
        if (go_up && has_up) {
            up = level_up(line - distance);
        }
        if (go_down && has_down) {
            down = level_down(line + distance);
        }

        if (distance == 0) {
            own = up.value_or(0);
            continue;
        }
        if (distance == 1) {
            // A line that begins a block, or ends one, takes the guide of the block.
            if (down && *down == own + 1) {
                go_up = false;
                guide = {line + 1, line + 1, *down};
                continue;
            }
            if (up && *up == own + 1) {
                go_down = false;
                guide = {line - 1, line - 1, *up};
                continue;
            }
            guide.level = own;
            if (guide.level == 0) {
                return guide;
            }
        }
        if (go_up) {
            if (up && *up >= guide.level) {
                guide.first_line = line - distance;
            } else {
                go_up = false;
            }
        }
        if (go_down) {
            if (down && *down >= guide.level) {
                guide.last_line = line + distance;
            } else {
                go_down = false;
            }
        }
    }
    return guide;
}

} // namespace anvil::core
