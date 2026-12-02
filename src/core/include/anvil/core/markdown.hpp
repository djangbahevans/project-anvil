#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::core {

// A span of running text in Markdown.
struct MarkdownInline {
    enum class Kind {
        // Plain text, in `text`.
        text,
        // Code, in `text`.
        code,
        emphasis,
        strong,
        strikethrough,
        // The `children` are what is shown, and `url` where the link leads to.
        link,
        // A line break inside a paragraph that the reader's layout may turn into a space.
        soft_break,
        // A line break that is kept.
        line_break,
    };

    Kind kind = Kind::text;
    std::string text = {};
    std::string url = {};
    std::vector<MarkdownInline> children = {};

    bool operator==(const MarkdownInline&) const = default;
};

// A block of Markdown.
struct MarkdownBlock {
    enum class Kind {
        paragraph,
        // Of `level` 1 to 6.
        heading,
        // The code is `text`, and `language` the first word after the opening fence.
        code_block,
        // Holds `children`.
        block_quote,
        // Holds the blocks of each of its `items`; numbered from `start` when `ordered`.
        list,
        rule,
    };

    Kind kind = Kind::paragraph;
    // The text of paragraphs and headings.
    std::vector<MarkdownInline> inlines = {};
    int level = 0;
    std::string text = {};
    std::string language = {};
    std::vector<MarkdownBlock> children = {};
    bool ordered = false;
    std::size_t start = 1;
    std::vector<std::vector<MarkdownBlock>> items = {};

    bool operator==(const MarkdownBlock&) const = default;
};

// The longest text that is read; the rest is dropped, so that the cost of reading a text that
// comes from an extension has a bound.
inline constexpr std::size_t markdown_limit = 100'000;

// Reads Markdown as VS Code shows it in a hover: CommonMark with strikethrough and the addresses
// that start with `http://` or `https://` made links, and without HTML, which is text. Block
// quotes and lists nest to 16 levels, and what is nested deeper is text. A link is kept whatever
// its address is, for the reader to decide which ones to follow; an image is its description.
// A reference link, whose address is given elsewhere, is text.
std::vector<MarkdownBlock> parse_markdown(std::string_view markdown);

} // namespace anvil::core
