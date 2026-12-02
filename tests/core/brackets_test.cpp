#include "anvil/core/brackets.hpp"
#include "line_spans.hpp"

#include <algorithm>
#include <gtest/gtest.h>
#include <random>
#include <string>

using namespace anvil::core;

namespace {

// A transcription of the recursive descent of VS Code's bracket pair parser (parser.ts): a list
// ends at a closing bracket of any kind that is open, an open bracket takes the closing bracket
// that follows its list only when it is of its kind, and a closing bracket that no list is waiting
// for is skipped.
class ReferenceParser {
public:
    explicit ReferenceParser(std::string_view text) : text_(text) {}

    std::vector<BracketPair> parse() {
        parse_list(0);
        std::ranges::sort(pairs_, {}, &BracketPair::open);
        return pairs_;
    }

private:
    static int opener(char c) {
        const std::string_view all = "([{";
        const auto at = all.find(c);
        return at == std::string_view::npos ? -1 : static_cast<int>(at);
    }
    static int closer(char c) {
        const std::string_view all = ")]}";
        const auto at = all.find(c);
        return at == std::string_view::npos ? -1 : static_cast<int>(at);
    }

    void parse_list(unsigned opened) {
        while (position_ < text_.size()) {
            const int closing = closer(text_[position_]);
            if (closing >= 0 && (opened >> closing & 1U)) {
                return;
            }
            parse_child(opened);
        }
    }

    void parse_child(unsigned opened) {
        const char c = text_[position_++];
        const int kind = opener(c);
        if (kind < 0) {
            return;
        }
        const std::size_t open = position_ - 1;
        parse_list(opened | (1U << kind));
        if (position_ < text_.size() && closer(text_[position_]) == kind) {
            pairs_.push_back({open, position_});
            ++position_;
        }
    }

    std::string_view text_;
    std::size_t position_ = 0;
    std::vector<BracketPair> pairs_;
};

bool contains(std::size_t bracket, std::size_t position) {
    return bracket <= position && position <= bracket + 1;
}

// VS Code's Go to Bracket on the pairs of the reference parser: matchBracket, then
// findEnclosingBrackets, then findNextBracket.
std::size_t reference_jump(std::string_view text, std::size_t position) {
    const std::vector<BracketPair> pairs = ReferenceParser(text).parse();

    std::optional<BracketPair> matched;
    std::size_t matched_start = 0;
    for (const BracketPair& pair : pairs) {
        if (!contains(pair.open, position) && !contains(pair.close, position)) {
            continue;
        }
        const std::size_t start = contains(pair.open, position) ? pair.open : pair.close;
        if (!matched || start >= matched_start) {
            matched = pair;
            matched_start = start;
        }
    }
    if (matched) {
        if (contains(matched->open, position) && !contains(matched->close, position)) {
            return matched->close;
        }
        return matched->open;
    }

    std::optional<BracketPair> enclosing;
    for (const BracketPair& pair : pairs) {
        if (pair.open < position && position < pair.close + 1) {
            enclosing = pair;
        }
    }
    if (enclosing) {
        return enclosing->close;
    }
    // The first bracket of the tree of pairs: one that opens, or closes a pair.
    for (std::size_t i = position; i < text.size(); ++i) {
        const bool opening = std::string_view("([{").find(text[i]) != std::string_view::npos;
        const bool closing =
            std::ranges::any_of(pairs, [i](const BracketPair& pair) { return pair.close == i; });
        if (opening || closing) {
            return i;
        }
    }
    return position;
}

} // namespace

TEST(Brackets, MatchesNestedAndSiblingPairsInTheOrderOfTheirOpeningBrackets) {
    const auto pairs = bracket_pairs("a(b[c]{d})(e)");
    EXPECT_EQ(pairs, (std::vector<BracketPair>{{1, 9}, {3, 5}, {6, 8}, {10, 12}}));
}

TEST(Brackets, AnOpenBracketThatIsNeverClosedAndAStrayClosingBracketAreLeftOut) {
    EXPECT_EQ(bracket_pairs("(a"), std::vector<BracketPair>{});
    EXPECT_EQ(bracket_pairs("a)"), std::vector<BracketPair>{});
    EXPECT_EQ(bracket_pairs("(a))"), (std::vector<BracketPair>{{0, 2}}));
}

TEST(Brackets, AClosingBracketClosesTheNearestOpenBracketOfItsKindAndLeavesTheOnesInsideOpen) {
    EXPECT_EQ(bracket_pairs("([)]"), (std::vector<BracketPair>{{0, 2}}));
    EXPECT_EQ(bracket_pairs("{(]}"), (std::vector<BracketPair>{{0, 3}}));
    EXPECT_EQ(bracket_pairs("([{)}"), (std::vector<BracketPair>{{0, 3}}));
}

TEST(Brackets, TheCaretBeforeOrAfterABracketJumpsToItsPartner) {
    const std::string text = "f(a, [b])";
    EXPECT_EQ(jump_to_bracket(text, 1), 8U);
    EXPECT_EQ(jump_to_bracket(text, 2), 8U);
    EXPECT_EQ(jump_to_bracket(text, 8), 1U);
    EXPECT_EQ(jump_to_bracket(text, 9), 1U);
    EXPECT_EQ(jump_to_bracket(text, 5), 7U);
    EXPECT_EQ(jump_to_bracket(text, 6), 7U);
    EXPECT_EQ(jump_to_bracket(text, 7), 5U);
}

TEST(Brackets, BetweenTwoBracketsTheLaterOneWins) {
    EXPECT_EQ(jump_to_bracket("(a)(b)", 3), 5U);
    EXPECT_EQ(jump_to_bracket("(a)(b)", 6), 3U);
}

TEST(Brackets, BetweenTheBracketsOfAnEmptyPairTheCaretGoesToTheOpeningBracket) {
    EXPECT_EQ(jump_to_bracket("a()b", 2), 1U);
}

TEST(Brackets, WithNoBracketAtTheCaretItGoesToTheClosingBracketOfTheInnermostPairAround) {
    const std::string text = "{ a (b c) d }";
    EXPECT_EQ(jump_to_bracket(text, 7), 8U);
    EXPECT_EQ(jump_to_bracket(text, 3), 12U);
    EXPECT_EQ(jump_to_bracket(text, 11), 12U);
}

TEST(Brackets, WithNoPairAroundItGoesToTheNextBracketThatOpensOrClosesAPair) {
    EXPECT_EQ(jump_to_bracket("ab (c)", 0), 3U);
    EXPECT_EQ(jump_to_bracket("ab )c(", 0), 5U) << "not the closing bracket that closes nothing";
    EXPECT_EQ(jump_to_bracket("ab (c", 0), 3U);
    EXPECT_EQ(jump_to_bracket("ab )c", 0), 0U) << "there is none";
}

TEST(Brackets, WithNoBracketAfterTheCaretItStaysWhereItIs) {
    EXPECT_EQ(jump_to_bracket("no brackets", 4), 4U);
    EXPECT_EQ(jump_to_bracket("(a) tail", 6), 6U);
    EXPECT_EQ(jump_to_bracket("", 0), 0U);
}

TEST(Brackets, PairsSpanLines) {
    const std::string text = "if (x) {\n  y;\n}\n";
    EXPECT_EQ(jump_to_bracket(text, 7), 14U);
    EXPECT_EQ(jump_to_bracket(text, 14), 7U);
    EXPECT_EQ(jump_to_bracket(text, 10), 14U);
}

TEST(BracketsModel, TheMatchingAndTheJumpAgreeWithTheTranscriptionOfVsCodesParser) {
    std::mt19937 random(11);
    const std::string alphabet = "([{)]}ab \n";
    for (int round = 0; round < 3000; ++round) {
        std::string text;
        const std::size_t length = random() % 16;
        for (std::size_t i = 0; i < length; ++i) {
            text.push_back(alphabet[random() % alphabet.size()]);
        }
        ASSERT_EQ(bracket_pairs(text), ReferenceParser(text).parse()) << text;
        for (std::size_t position = 0; position <= text.size(); ++position) {
            ASSERT_EQ(jump_to_bracket(text, position), reference_jump(text, position))
                << text << " at " << position;
        }
    }
}

// A stray closing bracket must not search every open bracket, or this takes minutes.
TEST(Brackets, ManyStrayClosingBracketsAreCheap) {
    const std::string text = std::string(200'000, '(') + std::string(200'000, ']') + ")";
    EXPECT_EQ(bracket_pairs(text), (std::vector<BracketPair>{{199'999, 400'000}}));
}

TEST(Brackets, TheTouchedAndTheEnclosingPair) {
    const std::vector<BracketPair> pairs = bracket_pairs("{ a(b)c() }");
    const auto at = [](const BracketPair* pair) {
        return pair ? static_cast<int>(pair->open) : -1;
    };
    EXPECT_EQ(at(touched_pair(pairs, 3)), 3);
    EXPECT_EQ(at(touched_pair(pairs, 6)), 3);
    EXPECT_EQ(at(touched_pair(pairs, 5)), 3);
    EXPECT_EQ(at(touched_pair(pairs, 2)), -1);
    EXPECT_EQ(at(touched_pair(pairs, 11)), 0);
    EXPECT_EQ(at(enclosing_pair(pairs, 4)), 3);
    EXPECT_EQ(at(enclosing_pair(pairs, 3)), 0);
    EXPECT_EQ(at(enclosing_pair(pairs, 0)), -1);
    EXPECT_EQ(at(enclosing_pair(pairs, 11)), -1);
}

TEST(Brackets, PairBesideIsThePairWhoseOpeningBracketEndsOrClosingBracketStartsAtTheOffset) {
    const std::vector<BracketPair> pairs = bracket_pairs("(a[b]) ()");
    ASSERT_EQ(pairs.size(), 3u);
    EXPECT_EQ(*pair_beside(pairs, 1), (BracketPair{0, 5}));
    EXPECT_EQ(*pair_beside(pairs, 5), (BracketPair{0, 5}));
    EXPECT_EQ(*pair_beside(pairs, 3), (BracketPair{2, 4}));
    EXPECT_EQ(*pair_beside(pairs, 4), (BracketPair{2, 4}));
    EXPECT_EQ(*pair_beside(pairs, 8), (BracketPair{7, 8})) << "an empty pair";
    EXPECT_EQ(pair_beside(pairs, 0), nullptr);
    EXPECT_EQ(pair_beside(pairs, 6), nullptr) << "after a closing bracket";
    EXPECT_EQ(pair_beside(pairs, 2), nullptr);
}

namespace {

// The spans of a text of one line that has a string, and a comment, from `begin` to `end`.
fixtures::LineSpans literals(std::size_t begin, std::size_t end,
                             std::string_view scope = "string.quoted.double") {
    fixtures::LineSpans spans;
    spans.lines[0] = {{begin, end, scope}};
    return spans;
}

} // namespace

TEST(Brackets, TheBracketsOfStringsCommentsAndRegularExpressionsAreLeftOut) {
    const Text text = *Text::from_utf8(R"j(f("("))j");
    const std::string content = text.to_string();
    EXPECT_EQ(bracket_pairs(content), (std::vector<BracketPair>{{3, 5}}));
    for (const char* scope : {"string.quoted.double", "comment.line", "string.regexp"}) {
        const fixtures::LineSpans spans = literals(2, 5, scope);
        EXPECT_EQ(bracket_pairs(content, ignore_in_literals(text, 0, spans, {0}, 1000)),
                  (std::vector<BracketPair>{{1, 5}}))
            << scope;
    }
    const fixtures::LineSpans code = literals(2, 5, "keyword.other");
    EXPECT_EQ(bracket_pairs(content, ignore_in_literals(text, 0, code, {0}, 1000)),
              (std::vector<BracketPair>{{3, 5}}))
        << "a span that is not a literal leaves nothing out";
}

TEST(Brackets, TheFilterOfAWindowGoesByTheOffsetsOfTheWindow) {
    const Text text = *Text::from_utf8("x\ny(\"(\")");
    fixtures::LineSpans spans;
    spans.lines[1] = {{2, 5, "string.quoted.double"}};
    const std::string window = text.slice(2, text.size() - 2);
    EXPECT_EQ(bracket_pairs(window, ignore_in_literals(text, 2, spans, {2}, 1000)),
              (std::vector<BracketPair>{{1, 5}}));
}

TEST(Brackets, GoToBracketSkipsTheBracketsInLiterals) {
    const Text text = *Text::from_utf8(R"j(a "(" b (c))j");
    const fixtures::LineSpans spans = literals(2, 5);
    const std::string content = text.to_string();
    const BracketFilter ignored = ignore_in_literals(text, 0, spans, {0}, 1000);
    EXPECT_EQ(jump_to_bracket(content, 0, ignored), 8U) << "the next bracket is the one in code";
    EXPECT_EQ(jump_to_bracket(content, 0), 3U) << "and without the filter, the one in the string";
    EXPECT_EQ(jump_to_bracket(content, 3, ignored), 8U) << "a bracket in a string is not one";
    EXPECT_EQ(jump_to_bracket(content, 9, ignored), 10U);
}

TEST(Brackets, TheHighlighterIsAskedAboutTheLinesNearTheCentersAndAtMostALimitOfThem) {
    std::string content;
    const std::size_t lines = max_bracket_lines + 500;
    for (std::size_t line = 0; line < lines; ++line) {
        content += "(\"(\")\n";
    }
    const Text text = *Text::from_utf8(content);
    const auto asked_with = [&](std::vector<std::size_t> centers, std::size_t around) {
        fixtures::LineSpans spans;
        for (std::size_t line = 0; line < lines; ++line) {
            spans.lines[line] = {{1, 4, "string.quoted.double"}};
        }
        bracket_pairs(content, ignore_in_literals(text, 0, spans, std::move(centers), around));
        return spans.asked;
    };
    EXPECT_EQ(asked_with({text.line_start(1000)}, 10), 21u) << "ten lines each way";
    EXPECT_EQ(asked_with({text.line_start(5)}, 10), 16u) << "the start of the document";
    EXPECT_EQ(asked_with({text.line_start(100), text.line_start(900)}, 5), 22u) << "two centers";
    EXPECT_EQ(asked_with({text.line_start(1000)}, lines), max_bracket_lines) << "the limit";
}

TEST(Brackets, TheBracketsOfLinesThatAreNotAskedAboutCount) {
    const Text text = *Text::from_utf8("(\"(\")\n(\"(\")\n(\"(\")\n");
    fixtures::LineSpans spans;
    for (std::size_t line = 0; line < 3; ++line) {
        spans.lines[line] = {{1, 4, "string.quoted.double"}};
    }
    const std::vector<BracketPair> pairs =
        bracket_pairs(text.to_string(), ignore_in_literals(text, 0, spans, {0}, 0));
    EXPECT_EQ(pairs.size(), 3u);
    EXPECT_EQ(pairs.front(), (BracketPair{0, 4})) << "the line that is asked about";
    EXPECT_EQ(pairs[1], (BracketPair{8, 10})) << "the others pair their brackets in the string";
}
