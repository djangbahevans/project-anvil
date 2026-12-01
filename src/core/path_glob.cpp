#include "anvil/core/glob.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace anvil::core {
namespace {

// VS Code turns a glob into a regular expression over the whole path (`parseRegExp` in
// `src/vs/base/common/glob.ts`). This parses a glob into the same pieces and matches them by
// backtracking, so that a match agrees with VS Code's on every pattern, including those that the
// segment matcher of `glob_match` reads differently: a leading `/` counts, and a `{` that is not
// closed swallows the rest of its segment.

struct Piece;
using Pieces = std::vector<Piece>;

struct Piece {
    enum class Kind {
        literal,       // `byte`
        any_character, // `?`: one character but a separator
        any_run,       // `*`: any characters but separators
        separator,     // the `/` between two segments: `/` or `\`
        set,           // `[...]`
        alternatives,  // `{a,b}`
        globstar,      // `**` between other segments
        trailing_globstar,
        anything, // a pattern that is only `**`
    };
    Kind kind = Kind::literal;
    char byte = 0;
    // Code point ranges of a set, and whether it matches what they do not.
    std::vector<std::pair<char32_t, char32_t>> ranges;
    bool negated = false;
    std::vector<Pieces> choices;
};

bool is_separator(char c) {
    return c == '/' || c == '\\';
}

// `splitGlobAware`: splits at `split`, but not inside `{}` or `[]`, which do not nest.
std::vector<std::string> split_glob_aware(std::string_view pattern, char split) {
    std::vector<std::string> segments;
    if (pattern.empty()) {
        return segments;
    }
    bool in_braces = false;
    bool in_brackets = false;
    std::string current;
    for (const char c : pattern) {
        if (c == split && !in_braces && !in_brackets) {
            segments.push_back(std::move(current));
            current.clear();
            continue;
        }
        if (c == '{') {
            in_braces = true;
        } else if (c == '}') {
            in_braces = false;
        } else if (c == '[') {
            in_brackets = true;
        } else if (c == ']') {
            in_brackets = false;
        }
        current += c;
    }
    if (!current.empty()) {
        segments.push_back(std::move(current));
    }
    return segments;
}

// The code points of UTF-8 text, a byte that is not part of a sequence standing for itself.
std::vector<char32_t> code_points(std::string_view text) {
    std::vector<char32_t> result;
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        std::size_t length = 1;
        char32_t value = lead;
        if (lead >= 0xF0 && lead < 0xF8) {
            length = 4;
            value = lead & 0x07u;
        } else if (lead >= 0xE0) {
            length = 3;
            value = lead & 0x0Fu;
        } else if (lead >= 0xC0) {
            length = 2;
            value = lead & 0x1Fu;
        }
        if (i + length > text.size() || (length > 1 && lead < 0xC0)) {
            length = 1;
            value = lead;
        }
        for (std::size_t k = 1; k < length; ++k) {
            value = (value << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3Fu);
        }
        result.push_back(value);
        i += length;
    }
    return result;
}

// The length in bytes of the character at the start of `text`.
std::size_t character_length(std::string_view text) {
    const auto lead = static_cast<unsigned char>(text.front());
    std::size_t length = 1;
    if (lead >= 0xF0 && lead < 0xF8) {
        length = 4;
    } else if (lead >= 0xE0) {
        length = 3;
    } else if (lead >= 0xC0) {
        length = 2;
    }
    return length <= text.size() ? length : 1;
}

Piece make_set(const std::string& members, bool negated) {
    Piece piece;
    piece.kind = Piece::Kind::set;
    piece.negated = negated;
    const std::vector<char32_t> points = code_points(members);
    for (std::size_t i = 0; i < points.size(); ++i) {
        if (i + 2 < points.size() && points[i + 1] == U'-') {
            piece.ranges.emplace_back(points[i], points[i + 2]);
            i += 2;
        } else {
            piece.ranges.emplace_back(points[i], points[i]);
        }
    }
    return piece;
}

Pieces parse_pieces(std::string_view pattern);

Piece literal(char byte) {
    Piece piece;
    piece.kind = Piece::Kind::literal;
    piece.byte = byte;
    return piece;
}

Piece plain(Piece::Kind kind) {
    Piece piece;
    piece.kind = kind;
    return piece;
}

void parse_segment(const std::string& segment, Pieces& out) {
    bool in_braces = false;
    std::string brace_text;
    bool in_brackets = false;
    std::string bracket_text;
    bool bracket_negated = false;
    bool bracket_started = false;
    for (const char c : segment) {
        if (c != '}' && in_braces) {
            brace_text += c;
            continue;
        }
        // `]` is a member of the set when it comes first.
        if (in_brackets && (c != ']' || !bracket_started)) {
            if ((c == '^' || c == '!') && !bracket_started) {
                bracket_negated = true;
                bracket_started = true;
            } else if (c != '/') {
                bracket_text += c;
                bracket_started = true;
            }
            continue;
        }
        switch (c) {
        case '{':
            in_braces = true;
            break;
        case '[':
            in_brackets = true;
            break;
        case '}': {
            Piece piece = plain(Piece::Kind::alternatives);
            for (const std::string& choice : split_glob_aware(brace_text, ',')) {
                piece.choices.push_back(parse_pieces(choice));
            }
            // A group with nothing in it, such as the second `}` of `{a,{b}}`, matches nothing.
            if (piece.choices.empty()) {
                piece.choices.emplace_back();
            }
            out.push_back(std::move(piece));
            in_braces = false;
            brace_text.clear();
            break;
        }
        case ']':
            out.push_back(make_set(bracket_text, bracket_negated));
            in_brackets = false;
            bracket_text.clear();
            bracket_negated = false;
            bracket_started = false;
            break;
        case '?':
            out.push_back(plain(Piece::Kind::any_character));
            break;
        case '*':
            out.push_back(plain(Piece::Kind::any_run));
            break;
        default:
            out.push_back(literal(c));
        }
    }
}

Pieces parse_pieces(std::string_view pattern) {
    Pieces pieces;
    if (pattern.empty()) {
        return pieces;
    }
    const std::vector<std::string> segments = split_glob_aware(pattern, '/');
    const bool only_globstars =
        std::ranges::all_of(segments, [](const std::string& segment) { return segment == "**"; });
    if (only_globstars) {
        pieces.push_back(plain(Piece::Kind::anything));
        return pieces;
    }
    bool previous_was_globstar = false;
    for (std::size_t index = 0; index < segments.size(); ++index) {
        const std::string& segment = segments[index];
        if (segment == "**") {
            if (!previous_was_globstar) {
                pieces.push_back(plain(index == segments.size() - 1 ? Piece::Kind::trailing_globstar
                                                                    : Piece::Kind::globstar));
            }
        } else {
            parse_segment(segment, pieces);
            // The slash after a segment, unless only a trailing `**` follows.
            if (index + 1 < segments.size() &&
                (segments[index + 1] != "**" || index + 2 < segments.size())) {
                pieces.push_back(plain(Piece::Kind::separator));
            }
        }
        previous_was_globstar = segment == "**";
    }
    return pieces;
}

using Continue = std::function<bool(std::size_t)>;

bool match_pieces(const Pieces& pieces, std::size_t index, std::string_view text, std::size_t at,
                  const Continue& next);

// `(?:SEP|NONSEP+ SEP)*?`, with `|SEP NONSEP+` too when it ends the pattern, as many times as
// it takes for the rest to match.
bool match_globstar(bool trailing, std::string_view text, std::size_t at, const Continue& next) {
    if (next(at)) {
        return true;
    }
    if (at >= text.size()) {
        return false;
    }
    if (is_separator(text[at])) {
        if (match_globstar(trailing, text, at + 1, next)) {
            return true;
        }
        if (trailing) {
            for (std::size_t end = at + 1; end < text.size() && !is_separator(text[end]); ++end) {
                if (next(end + 1)) {
                    return true;
                }
                if (match_globstar(trailing, text, end + 1, next)) {
                    return true;
                }
            }
        }
        return false;
    }
    std::size_t end = at;
    while (end < text.size() && !is_separator(text[end])) {
        ++end;
    }
    return end < text.size() && match_globstar(trailing, text, end + 1, next);
}

bool match_pieces(const Pieces& pieces, std::size_t index, std::string_view text, std::size_t at,
                  const Continue& next) {
    if (index == pieces.size()) {
        return next(at);
    }
    const Piece& piece = pieces[index];
    const auto rest = [&](std::size_t after) {
        return match_pieces(pieces, index + 1, text, after, next);
    };
    switch (piece.kind) {
    case Piece::Kind::literal:
        return at < text.size() && text[at] == piece.byte && rest(at + 1);
    case Piece::Kind::any_character:
        return at < text.size() && !is_separator(text[at]) &&
               rest(at + character_length(text.substr(at)));
    case Piece::Kind::any_run: {
        for (std::size_t end = at;; ++end) {
            if (rest(end)) {
                return true;
            }
            if (end >= text.size() || is_separator(text[end])) {
                return false;
            }
        }
    }
    case Piece::Kind::separator:
        return at < text.size() && is_separator(text[at]) && rest(at + 1);
    case Piece::Kind::set: {
        // A set that is negated matches a separator too, as a regular expression's does.
        if (at >= text.size()) {
            return false;
        }
        const std::size_t length = character_length(text.substr(at));
        const char32_t point = code_points(text.substr(at, length)).front();
        bool found = false;
        for (const auto& [low, high] : piece.ranges) {
            found = found || (low <= point && point <= high);
        }
        return found != piece.negated && rest(at + length);
    }
    case Piece::Kind::alternatives:
        for (const Pieces& choice : piece.choices) {
            if (match_pieces(choice, 0, text, at, rest)) {
                return true;
            }
        }
        return false;
    case Piece::Kind::globstar:
        return match_globstar(false, text, at, rest);
    case Piece::Kind::trailing_globstar:
        return match_globstar(true, text, at, rest);
    case Piece::Kind::anything:
        for (std::size_t end = at; end <= text.size(); ++end) {
            if (rest(end)) {
                return true;
            }
        }
        return false;
    }
    return false;
}

} // namespace

bool glob_match_path(std::string_view pattern, std::string_view path) {
    const Pieces pieces = parse_pieces(pattern);
    return match_pieces(pieces, 0, path, 0, [&](std::size_t at) { return at == path.size(); });
}

} // namespace anvil::core
