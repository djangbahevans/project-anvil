#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace anvil::core {

// A group in the format of a transform: `$1`, `${1:/upcase}`, `${1:+yes}`, `${1:-no}` and
// `${1:?yes:no}`.
struct SnippetFormat {
    std::uint64_t group = 0;
    std::string shorthand = {};
    std::optional<std::string> if_value = {};
    std::optional<std::string> else_value = {};

    bool operator==(const SnippetFormat&) const = default;
};

// `/pattern/format/options`, with the pattern and the options of a JavaScript regular expression.
struct SnippetTransform {
    std::string pattern;
    std::string options;
    std::vector<std::variant<std::string, SnippetFormat>> format;

    bool operator==(const SnippetTransform&) const = default;
};

// One place of a tab stop in the text that a snippet writes.
struct SnippetPlaceholder {
    // Zero is the final tab stop.
    std::uint64_t index = 0;
    // Byte offsets in the text.
    std::size_t begin = 0;
    std::size_t end = 0;
    // The position in the list of the nearest placeholder around this one.
    std::optional<std::size_t> enclosing = {};
    std::vector<std::string> choices = {};
    std::optional<SnippetTransform> transform = {};
};

struct SnippetExpansion {
    std::string text;
    // Every place of every tab stop, in the order of the text, an outer one before those inside
    // it. A snippet with tab stops and no `$0` has one at its end.
    std::vector<SnippetPlaceholder> placeholders;
};

// Rewrites a piece of a snippet's own text before it is written: `at_start` when nothing is written
// before it, `after_line_break` when it starts a line.
using SnippetTextFilter =
    std::function<std::string(std::string_view text, bool at_start, bool after_line_break)>;

// The indentation of the last text marker before the variable, or no marker yet.
using SnippetVariableResolver = std::function<std::optional<std::string>(
    std::string_view name, std::optional<std::string_view> indentation)>;

// Writes out a snippet as VS Code's `SnippetParser` reads it (`snippetParser.ts`):
//
// - `$1` and `${1}` are tab stops, `${1:text}` one with a default, which every place of the number
//   shows (the first default that is given is the one), and `${1|one,two|}` one with choices, of
//   which the first is written.
// - `$name` and `${name}` resolve through `variables`, falling back to their default or nothing.
// - `/pattern/format/options` transforms a tab stop or a variable and is not applied.
// - `\$`, `\}` and `\\` write the character, and what is not written in this syntax is itself.
// The `filter` is given every piece of text except the options of a choice.
SnippetExpansion expand_snippet(std::string_view snippet, const SnippetTextFilter& filter = {},
                                const SnippetVariableResolver& variables = {});

// `text` as a snippet that writes out as itself, for text that is inserted as a snippet but has
// none of its syntax.
std::string escape_snippet(std::string_view text);

} // namespace anvil::core
