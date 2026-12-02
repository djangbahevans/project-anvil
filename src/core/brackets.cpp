#include "anvil/core/brackets.hpp"

#include "anvil/core/auto_closing.hpp"

#include <algorithm>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace anvil::core {
namespace {

constexpr std::size_t none = std::numeric_limits<std::size_t>::max();

constexpr std::string_view openers = "([{";
constexpr std::string_view closers = ")]}";

bool touches(std::size_t bracket, std::size_t offset) {
    return offset == bracket || offset == bracket + 1;
}

} // namespace

BracketFilter ignore_in_literals(const Text& text, std::size_t base, const Highlighter& highlighter,
                                 std::vector<std::size_t> centers, std::size_t lines_around) {
    struct Near {
        std::size_t begin;
        std::size_t end;
    };
    struct Asked {
        std::vector<Near> near;
        std::size_t line_begin = 0;
        std::size_t line_end = 0;
        bool asked = false;
        std::string line;
        std::vector<HighlightSpan> spans;
        std::size_t lines = 0;
    };
    auto state = std::make_shared<Asked>();
    for (const std::size_t center : centers) {
        const std::size_t line = text.position_at(std::min(center, text.size())).line;
        const std::size_t last = std::min(text.line_count() - 1, line + lines_around);
        state->near.push_back(
            {text.line_start(line - std::min(line, lines_around)), text.line_end(last)});
    }
    return [&text, base, &highlighter, state](std::size_t offset) {
        const std::size_t at = base + offset;
        if (!state->asked || at < state->line_begin || at > state->line_end) {
            if (!std::ranges::any_of(
                    state->near,
                    [at](const Near& near) { return near.begin <= at && at <= near.end; }) ||
                ++state->lines > max_bracket_lines) {
                return false;
            }
            const std::size_t line = text.position_at(at).line;
            state->line_begin = text.line_start(line);
            state->line_end = text.line_end(line);
            state->line = text.slice(state->line_begin, state->line_end - state->line_begin);
            state->spans = highlighter.spans(line);
            state->asked = true;
        }
        std::size_t column = 0;
        for (std::size_t i = 0; i < at - state->line_begin; ++i) {
            const auto byte = static_cast<unsigned char>(state->line[i]);
            column += (byte & 0xC0) == 0x80 ? 0 : byte >= 0xF0 ? 2 : 1;
        }
        return std::ranges::any_of(state->spans, [&](const HighlightSpan& span) {
            return span.begin <= column && column < span.end &&
                   token_type_of(span.scope) != TokenType::other;
        });
    };
}

std::vector<BracketPair> bracket_pairs(std::string_view text, const BracketFilter& ignored) {
    struct Open {
        std::size_t kind;
        std::size_t pair;
    };
    std::vector<BracketPair> pairs;
    std::vector<Open> stack;
    // The open brackets of each kind, so that a stray closing bracket does not search the stack.
    std::size_t open[openers.size()] = {};
    for (std::size_t i = 0; i < text.size(); ++i) {
        const bool bracket = openers.find(text[i]) != std::string_view::npos ||
                             closers.find(text[i]) != std::string_view::npos;
        if (bracket && ignored && ignored(i)) {
            continue;
        }
        if (const std::size_t kind = openers.find(text[i]); kind != std::string_view::npos) {
            pairs.push_back({i, none});
            stack.push_back({kind, pairs.size() - 1});
            ++open[kind];
        } else if (const std::size_t closing = closers.find(text[i]);
                   closing != std::string_view::npos && open[closing] > 0) {
            while (stack.back().kind != closing) {
                --open[stack.back().kind];
                stack.pop_back();
            }
            pairs[stack.back().pair].close = i;
            --open[closing];
            stack.pop_back();
        }
    }
    std::erase_if(pairs, [](const BracketPair& pair) { return pair.close == none; });
    return pairs;
}

const BracketPair* touched_pair(const std::vector<BracketPair>& pairs, std::size_t offset) {
    const BracketPair* touched = nullptr;
    std::size_t touched_start = 0;
    for (const BracketPair& pair : pairs) {
        const std::size_t start = touches(pair.open, offset) ? pair.open : pair.close;
        if ((touches(pair.open, offset) || touches(pair.close, offset)) &&
            (!touched || start >= touched_start)) {
            touched = &pair;
            touched_start = start;
        }
    }
    return touched;
}

const BracketPair* enclosing_pair(const std::vector<BracketPair>& pairs, std::size_t offset) {
    const BracketPair* enclosing = nullptr;
    for (const BracketPair& pair : pairs) {
        if (pair.open < offset && offset < pair.close) {
            enclosing = &pair;
        }
    }
    return enclosing;
}

const BracketPair* pair_beside(const std::vector<BracketPair>& pairs, std::size_t offset) {
    for (const BracketPair& pair : pairs) {
        if (pair.open + 1 == offset) {
            return &pair;
        }
    }
    for (const BracketPair& pair : pairs) {
        if (pair.close == offset) {
            return &pair;
        }
    }
    return nullptr;
}

std::size_t jump_to_bracket(std::string_view text, std::size_t offset,
                            const BracketFilter& ignored) {
    const std::vector<BracketPair> pairs = bracket_pairs(text, ignored);

    if (const BracketPair* touched = touched_pair(pairs, offset)) {
        if (touches(touched->open, offset) && !touches(touched->close, offset)) {
            return touched->close;
        }
        return touched->open;
    }
    if (const BracketPair* enclosing = enclosing_pair(pairs, offset)) {
        return enclosing->close;
    }

    // A closing bracket that closes nothing is not the next bracket, as in VS Code's tree of pairs.
    std::vector<std::size_t> closing;
    for (const BracketPair& pair : pairs) {
        closing.push_back(pair.close);
    }
    std::ranges::sort(closing);
    for (std::size_t i = std::min(offset, text.size()); i < text.size(); ++i) {
        const bool opening = openers.find(text[i]) != std::string_view::npos;
        const bool closes = closers.find(text[i]) != std::string_view::npos &&
                            std::ranges::binary_search(closing, i);
        if ((opening || closes) && !(ignored && ignored(i))) {
            return i;
        }
    }
    return offset;
}

} // namespace anvil::core
