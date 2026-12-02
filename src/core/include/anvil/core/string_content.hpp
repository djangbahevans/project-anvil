#pragma once

#include "anvil/core/highlighter.hpp"
#include "anvil/core/selection.hpp"
#include "anvil/core/text.hpp"

#include <cstddef>
#include <optional>
#include <vector>

namespace anvil::core {

// What a double click at `offset` selects inside a string, as VS Code's `_trySelectStringContent`
// does: the text between the quotes (`"`, `'` or a backtick) of the string that the highlighter's
// `spans` of the line show, when `offset` is just inside the opening quote or the closing one, and
// the string is on one line and has no right-to-left text. A span is part of a string when its
// scope is a string or an escape sequence.
std::optional<Selection> string_content_at(const Text& text, std::size_t offset,
                                           const std::vector<HighlightSpan>& spans);

// What the text just before an offset is part of, by the scope of the highlighter's span there: a
// comment, a string, or neither. The start of a line, a line that has no spans, and a place no span
// covers are neither.
enum class SyntaxContext { code, comment, string };
SyntaxContext syntax_context_before(const Text& text, const Highlighter& highlighter,
                                    std::size_t offset);

} // namespace anvil::core
