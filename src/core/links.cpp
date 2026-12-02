#include "anvil/core/links.hpp"

#include <algorithm>
#include <array>
#include <cstdint>

namespace anvil::core {
namespace {

enum class State {
    invalid,
    start,
    h,
    ht,
    htt,
    http,
    f,
    fi,
    fil,
    before_colon,
    after_colon,
    almost_there,
    end,
    accept,
};

char32_t lower(char32_t c) {
    return c >= U'A' && c <= U'Z' ? c - U'A' + U'a' : c;
}

// The state machine of `http://`, `https://` and `file://`, in any case.
State next_state(State state, char32_t c) {
    c = lower(c);
    switch (state) {
    case State::start:
        return c == U'h' ? State::h : c == U'f' ? State::f : State::invalid;
    case State::h:
        return c == U't' ? State::ht : State::invalid;
    case State::ht:
        return c == U't' ? State::htt : State::invalid;
    case State::htt:
        return c == U'p' ? State::http : State::invalid;
    case State::http:
        return c == U's' ? State::before_colon : c == U':' ? State::after_colon : State::invalid;
    case State::f:
        return c == U'i' ? State::fi : State::invalid;
    case State::fi:
        return c == U'l' ? State::fil : State::invalid;
    case State::fil:
        return c == U'e' ? State::before_colon : State::invalid;
    case State::before_colon:
        return c == U':' ? State::after_colon : State::invalid;
    case State::after_colon:
        return c == U'/' ? State::almost_there : State::invalid;
    case State::almost_there:
        return c == U'/' ? State::end : State::invalid;
    default:
        return State::invalid;
    }
}

enum class CharacterClass { none, force_termination, cannot_end_in };

CharacterClass classify(char32_t c) {
    static constexpr std::array<char32_t, 36> terminating{
        U' ',  U'\t', U'<',  U'>',  U'\'', U'"',  U'、', U'。', U'｡',  U'､',  U'，', U'．',
        U'：', U'；', U'‘',  U'〈', U'「', U'『', U'〔', U'（', U'［', U'｛', U'｢',  U'｣',
        U'｝', U'］', U'）', U'〕', U'』', U'」', U'〉', U'’',  U'｀', U'～', U'…',  U'|'};
    if (std::ranges::find(terminating, c) != terminating.end()) {
        return CharacterClass::force_termination;
    }
    return c == U'.' || c == U',' || c == U';' || c == U':' ? CharacterClass::cannot_end_in
                                                            : CharacterClass::none;
}

// A line as code points with the byte offset of each, and of its end.
struct Points {
    std::vector<char32_t> codes;
    std::vector<std::size_t> bytes;
};

Points decode(std::string_view line) {
    Points points;
    for (std::size_t at = 0; at < line.size();) {
        const auto lead = static_cast<unsigned char>(line[at]);
        const std::size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
        char32_t code = length == 1 ? lead : lead & (0xFFU >> (length + 1));
        for (std::size_t i = 1; i < length && at + i < line.size(); ++i) {
            code = (code << 6) | (static_cast<unsigned char>(line[at + i]) & 0x3FU);
        }
        points.codes.push_back(code);
        points.bytes.push_back(at);
        at += length;
    }
    points.bytes.push_back(line.size());
    return points;
}

Link make_link(std::string_view line, const Points& points, std::size_t begin, std::size_t end) {
    // The address does not end in certain characters.
    std::size_t last = end - 1;
    do {
        if (classify(points.codes[last]) != CharacterClass::cannot_end_in) {
            break;
        }
        --last;
    } while (last > begin);

    // Nor in a closing bracket whose opening one is just before it.
    if (begin > 0) {
        const char32_t before = points.codes[begin - 1];
        const char32_t closing = points.codes[last];
        if ((before == U'(' && closing == U')') || (before == U'[' && closing == U']') ||
            (before == U'{' && closing == U'}')) {
            --last;
        }
    }
    const std::size_t from = points.bytes[begin];
    const std::size_t to = points.bytes[last + 1];
    return {from, to, std::string(line.substr(from, to - from))};
}

} // namespace

std::vector<Link> links_in_line(std::string_view line) {
    const Points points = decode(line);
    const std::size_t length = points.codes.size();
    std::vector<Link> result;

    std::size_t j = 0;
    std::size_t begin = 0;
    char32_t begin_code = 0;
    State state = State::start;
    bool open_parens = false;
    bool open_square = false;
    bool in_square = false;
    bool open_curly = false;

    while (j < length) {
        bool reset = false;
        const char32_t c = points.codes[j];

        if (state == State::accept) {
            CharacterClass kind = CharacterClass::none;
            switch (c) {
            case U'(':
                open_parens = true;
                break;
            case U')':
                kind = open_parens ? CharacterClass::none : CharacterClass::force_termination;
                break;
            case U'[':
                in_square = true;
                open_square = true;
                break;
            case U']':
                in_square = false;
                kind = open_square ? CharacterClass::none : CharacterClass::force_termination;
                break;
            case U'{':
                open_curly = true;
                break;
            case U'}':
                kind = open_curly ? CharacterClass::none : CharacterClass::force_termination;
                break;
            // A quote is part of an address only when another quote began it.
            case U'\'':
            case U'"':
            case U'`':
                if (begin_code == c) {
                    kind = CharacterClass::force_termination;
                } else if (begin_code == U'\'' || begin_code == U'"' || begin_code == U'`') {
                    kind = CharacterClass::none;
                } else {
                    kind = CharacterClass::force_termination;
                }
                break;
            case U'*':
                kind =
                    begin_code == U'*' ? CharacterClass::force_termination : CharacterClass::none;
                break;
            case U' ':
                kind = in_square ? CharacterClass::none : CharacterClass::force_termination;
                break;
            default:
                kind = classify(c);
            }
            if (kind == CharacterClass::force_termination) {
                result.push_back(make_link(line, points, begin, j));
                reset = true;
            }
        } else if (state == State::end) {
            CharacterClass kind;
            if (c == U'[') {
                // The authority can hold an IPv6 address, which has brackets.
                open_square = true;
                kind = CharacterClass::none;
            } else {
                kind = classify(c);
            }
            if (kind == CharacterClass::force_termination) {
                reset = true;
            } else {
                state = State::accept;
            }
        } else {
            state = next_state(state, c);
            if (state == State::invalid) {
                reset = true;
            }
        }

        if (reset) {
            state = State::start;
            open_parens = false;
            open_square = false;
            open_curly = false;
            begin = j + 1;
            begin_code = c;
        }
        ++j;
    }
    if (state == State::accept) {
        result.push_back(make_link(line, points, begin, length));
    }
    return result;
}

std::optional<Link> link_at(const Text& text, std::size_t offset) {
    offset = std::min(offset, text.size());
    const std::size_t line = text.position_at(offset).line;
    const std::size_t line_begin = text.line_start(line);
    for (Link& link : links_in_line(text.line(line))) {
        if (line_begin + link.begin <= offset && offset < line_begin + link.end) {
            link.begin += line_begin;
            link.end += line_begin;
            return link;
        }
    }
    return std::nullopt;
}

bool is_openable_link(std::string_view url) {
    const std::size_t colon = url.find(':');
    if (colon == std::string_view::npos) {
        return false;
    }
    std::string scheme(url.substr(0, colon));
    std::ranges::transform(scheme, scheme.begin(), [](char c) {
        return static_cast<char>(lower(static_cast<unsigned char>(c)));
    });
    return scheme == "http" || scheme == "https" || scheme == "mailto";
}

} // namespace anvil::core
