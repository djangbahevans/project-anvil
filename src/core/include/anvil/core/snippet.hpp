#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace anvil::core {

// A snippet written out: its text with every place filled in by what it has there, and where the
// caret goes.
struct SnippetExpansion {
    std::string text;
    // Where the user starts: the first tab stop (the lowest number above zero) with the text that
    // it has, which is selected, or the final tab stop `$0`, or the end of the text.
    std::size_t select_start = 0;
    std::size_t select_end = 0;
};

// Writes out a snippet in the syntax of VS Code's snippets, which is that of TextMate's, without
// the session that lets the user move between the tab stops:
//
// - `$1` and `${1}` are tab stops, and `${1:text}` one with a default, which every place that has
//   the number shows. The first default that is given is the one; `${1:a ${2:b}}` nests.
// - `${1|one,two|}` is a choice, of which the first is shown.
// - `$name` and `${name}` are variables, which are none that a completion knows: they are the
//   name, or the default of `${name:text}`.
// - A transformation, `${1/pattern/format/options}`, is left out.
// - `\$`, `\}` and `\\` write the character. A `$` that starts nothing is itself.
//
// No `$1` or `${...}` of the syntax is left in the text.
SnippetExpansion expand_snippet(std::string_view snippet);

// `text` as a snippet that writes out as itself, for text that is inserted as a snippet but has
// none of its syntax.
std::string escape_snippet(std::string_view text);

} // namespace anvil::core
