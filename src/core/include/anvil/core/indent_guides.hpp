#pragma once

#include "anvil/core/text.hpp"

#include <cstddef>
#include <vector>

// VS Code's indent guides (`guidesTextModelPart.ts`). A line has a guide for every level of its
// indentation, with levels as wide as the tab size, and a line of spaces and tabs alone takes its
// number from the lines with text around it. Lines are counted from zero.
namespace anvil::core {

// How many lines are looked through, from a blank line for a line with text, and from the caret for
// the ends of its block. Beyond it there is taken to be nothing, so that the cost of painting does
// not grow with the document.
inline constexpr std::size_t indent_guide_reach = 10'000;

// The number of guides of each line from `first` to `last`. `off_side` is `folding.offSide` of the
// language, whose blocks end with their indentation rather than with a closing line.
std::vector<std::size_t> indent_guide_levels(const Text& text, std::size_t first, std::size_t last,
                                             std::size_t tab_size, bool off_side);

// The guide of the block around the caret: the `level`th, counted from one, of the lines from
// `first_line` to `last_line`. No guide at level zero.
struct ActiveIndentGuide {
    std::size_t first_line = 0;
    std::size_t last_line = 0;
    std::size_t level = 0;

    bool operator==(const ActiveIndentGuide&) const = default;
};

// The active guide for a caret on `line`, whose ends are followed no further than the lines
// `first_shown` to `last_shown` that are on screen. A line that begins or ends a block takes the
// guide of that block rather than that of the one around it.
ActiveIndentGuide active_indent_guide(const Text& text, std::size_t line, std::size_t first_shown,
                                      std::size_t last_shown, std::size_t tab_size, bool off_side);

} // namespace anvil::core
