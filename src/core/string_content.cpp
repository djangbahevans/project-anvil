#include "anvil/core/string_content.hpp"

#include <algorithm>
#include <string>
#include <string_view>

namespace anvil::core {
namespace {

bool is_string(std::string_view scope) {
    return scope.starts_with("string") || scope.starts_with("constant.character.escape");
}

// The letters and marks of the scripts written from right to left, as `containsRTL` of VS Code
// finds them.
bool is_right_to_left(char32_t c) {
    return c == 0x05BE || c == 0x05C0 || c == 0x05C3 || c == 0x05C6 || c == 0x200F ||
           (c >= 0x05D0 && c <= 0x05F4) || (c >= 0x0600 && c <= 0x08C9) ||
           (c >= 0xFB1D && c <= 0xFDFC) || (c >= 0xFE70 && c <= 0xFEFC) ||
           (c >= 0x10800 && c <= 0x10FFF) || (c >= 0x1E800 && c <= 0x1EEBB);
}

struct Token {
    std::size_t begin;
    std::size_t end;
    bool string;
};

} // namespace

std::optional<Selection> string_content_at(const Text& text, std::size_t offset,
                                           const std::vector<HighlightSpan>& spans) {
    const std::size_t line = text.position_at(offset).line;
    const std::size_t line_begin = text.line_start(line);
    const std::string content =
        text.substr(line_begin, text.line_end(line) - line_begin).to_string();

    // The byte offset in the line of each UTF-16 column, and the code point that starts there.
    std::vector<std::size_t> bytes;
    std::vector<char32_t> points;
    for (std::size_t at = 0; at < content.size();) {
        const auto lead = static_cast<unsigned char>(content[at]);
        const std::size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
        char32_t point = length == 1 ? lead : lead & (0xFF >> (length + 1));
        for (std::size_t i = 1; i < length && at + i < content.size(); ++i) {
            point = (point << 6) | (static_cast<unsigned char>(content[at + i]) & 0x3F);
        }
        for (std::size_t unit = 0; unit < (length == 4 ? 2U : 1U); ++unit) {
            bytes.push_back(at);
            points.push_back(unit == 0 ? point : 0);
        }
        at += length;
    }
    bytes.push_back(content.size());
    const std::size_t units = bytes.size() - 1;
    const std::size_t column = static_cast<std::size_t>(
        std::ranges::lower_bound(bytes, offset - line_begin) - bytes.begin());

    // The tokens cover the line: what no span covers is not a string.
    std::vector<Token> tokens;
    std::size_t covered = 0;
    for (const HighlightSpan& span : spans) {
        const std::size_t begin = std::min(span.begin, units);
        const std::size_t end = std::min(span.end, units);
        if (begin > covered) {
            tokens.push_back({covered, begin, false});
        }
        if (end > begin) {
            tokens.push_back({begin, end, is_string(span.scope)});
            covered = end;
        }
    }
    if (covered < units) {
        tokens.push_back({covered, units, false});
    }
    if (tokens.empty()) {
        return std::nullopt;
    }

    std::size_t first = tokens.size() - 1;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        if (tokens[i].begin <= column && column < tokens[i].end) {
            first = i;
            break;
        }
    }
    std::size_t last = first;
    while (first > 0 && tokens[first - 1].string) {
        --first;
    }
    while (last + 1 < tokens.size() && tokens[last + 1].string) {
        ++last;
    }
    const std::size_t begin = tokens[first].begin;
    const std::size_t end = tokens[last].end;
    if (column != begin + 1 && column + 1 != end) {
        return std::nullopt;
    }
    const char quote = content[bytes[begin]];
    if (quote != '"' && quote != '\'' && quote != '`') {
        return std::nullopt;
    }
    if (end < 1 || content[bytes[end - 1]] != quote) {
        return std::nullopt;
    }
    for (std::size_t unit = begin + 1; unit + 1 < end; ++unit) {
        if (is_right_to_left(points[unit])) {
            return std::nullopt;
        }
    }
    return Selection{line_begin + bytes[begin + 1], line_begin + bytes[end - 1]};
}

SyntaxContext syntax_context_before(const Text& text, const Highlighter& highlighter,
                                    std::size_t offset) {
    const Position position = text.position_at(offset);
    if (position.column == 0) {
        return SyntaxContext::code;
    }
    const std::size_t column = position.column - 1;
    for (const HighlightSpan& span : highlighter.spans(position.line)) {
        if (span.begin <= column && column < span.end) {
            if (span.scope.starts_with("comment")) {
                return SyntaxContext::comment;
            }
            return is_string(span.scope) ? SyntaxContext::string : SyntaxContext::code;
        }
    }
    return SyntaxContext::code;
}

} // namespace anvil::core
