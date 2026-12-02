#pragma once

#include "anvil/core/text.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::core {

// A web address in a line of text: `http://`, `https://` or `file://` and what follows it, as VS
// Code's link computer (`linkComputer.ts`) finds it.
struct Link {
    // Byte offsets of the address in the line, `end` not included.
    std::size_t begin = 0;
    std::size_t end = 0;
    std::string url;

    bool operator==(const Link&) const = default;
};

// The addresses of one line, in order. An address ends at a space, a quote that did not start it,
// an angle bracket, a closing bracket that has no opening one in the address, or a character such
// as an ideographic comma; it does not end in `.`, `,`, `;` or `:`, nor in a closing bracket that
// the character before it opens.
std::vector<Link> links_in_line(std::string_view line);

// The address that has the byte `offset` of the text in it, `end` not counting. `begin` and `end`
// are offsets of the text.
std::optional<Link> link_at(const Text& text, std::size_t offset);

// Whether the address is one that the editor opens: `http`, `https` or `mailto`.
bool is_openable_link(std::string_view url);

} // namespace anvil::core
