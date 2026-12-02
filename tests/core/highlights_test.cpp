#include "anvil/core/brackets.hpp"
#include "anvil/core/highlights.hpp"
#include "line_spans.hpp"

#include <algorithm>
#include <gtest/gtest.h>
#include <random>
#include <string>

using namespace anvil::core;

namespace {

Text make(const std::string& text) {
    return *Text::from_utf8(text);
}

using Offsets = std::vector<std::size_t>;

Offsets brackets(const std::string& text, std::vector<Selection> selections,
                 MatchBrackets mode = MatchBrackets::near) {
    const Text content = make(text);
    return matched_brackets(content, 0, content.size(), selections, mode);
}

Offsets at(const std::string& text, std::size_t caret, MatchBrackets mode = MatchBrackets::near) {
    return brackets(text, {Selection::caret(caret)}, mode);
}

std::optional<Query> selection_query(const std::string& text, std::vector<Selection> selections,
                                     bool match_case = false, bool whole_word = false) {
    return selection_highlight_query(make(text), SelectionSet::from(std::move(selections)),
                                     match_case, whole_word);
}

std::string word_of(const std::string& text, Selection selection) {
    const std::optional<Query> query = word_highlight_query(make(text), selection);
    return query ? query->pattern : std::string("-");
}

} // namespace

TEST(MatchedBrackets, ACaretBeforeOrAfterABracketMarksItsPair) {
    for (const std::size_t caret : {1u, 2u, 3u, 4u}) {
        EXPECT_EQ(at("a(b)c", caret), (Offsets{1, 3})) << caret;
    }
    EXPECT_EQ(at("a(b)c", 0), Offsets{});
    EXPECT_EQ(at("a(b)c", 5), Offsets{});
    EXPECT_EQ(at("a(bc", 2), Offsets{});
    EXPECT_EQ(at("()[]", 2), (Offsets{2, 3}));
}

TEST(MatchedBrackets, AlwaysMarksThePairAroundACaretThatTouchesNone) {
    const std::string text = "{ a ( b ) c } d";
    EXPECT_EQ(at(text, 7, MatchBrackets::always), (Offsets{4, 8}));
    EXPECT_EQ(at(text, 11, MatchBrackets::always), (Offsets{0, 12}));
    EXPECT_EQ(at(text, 7), Offsets{});
    EXPECT_EQ(at(text, 4, MatchBrackets::always), (Offsets{4, 8}));
    EXPECT_EQ(at(text, 15, MatchBrackets::always), Offsets{});
    EXPECT_EQ(at(text, 4, MatchBrackets::never), Offsets{});
}

TEST(MatchedBrackets, EveryCaretMarksAPairOnceAndASelectionMarksNone) {
    const std::string text = "(a) [b] {c}";
    EXPECT_EQ(brackets(text, {Selection::caret(9), Selection::caret(1), Selection::caret(2)}),
              (Offsets{0, 2, 8, 10}));
    EXPECT_EQ(brackets(text, {{0, 1}, Selection::caret(5)}), (Offsets{4, 6}));
}

TEST(MatchedBrackets, MoreThanAHundredSelectionsMarkNothing) {
    const std::string text = "()" + std::string(200, ' ');
    std::vector<Selection> selections;
    for (std::size_t i = 0; i < 100; ++i) {
        selections.push_back(Selection::caret(i));
    }
    EXPECT_EQ(brackets(text, selections), (Offsets{0, 1}));
    selections.push_back(Selection::caret(100));
    EXPECT_EQ(brackets(text, selections), Offsets{});
}

TEST(MatchedBrackets, ThePartnerIsLookedForADistanceBeyondWhatIsShown) {
    constexpr std::size_t distance = bracket_search_distance;
    const std::size_t shown = distance + 100;
    const std::string before(shown - distance, '.');
    const std::string after(distance + 100, '.');
    // The opening bracket is the first byte within reach, the closing one the last.
    const std::string reached = before + "(" + std::string(distance - 1, '.') +
                                std::string(distance - 1, '.') + ")" + after;
    const std::size_t open = before.size();
    const std::size_t close = open + 2 * distance - 1;
    const Text content = make(reached);
    EXPECT_EQ(
        matched_brackets(content, shown, shown, {Selection::caret(open)}, MatchBrackets::near),
        (Offsets{open, close}));
    EXPECT_EQ(
        matched_brackets(content, shown, shown, {Selection::caret(close + 1)}, MatchBrackets::near),
        (Offsets{open, close}));
    // One byte further, on either side.
    EXPECT_EQ(matched_brackets(content, shown + 1, shown + 1, {Selection::caret(close)},
                               MatchBrackets::near),
              Offsets{});
    EXPECT_EQ(matched_brackets(content, shown - 1, shown - 1, {Selection::caret(open)},
                               MatchBrackets::near),
              Offsets{});
}

TEST(MatchedBrackets, AWindowGivesThePairsOfTheWholeText) {
    // Balanced text of random nesting, much longer than the window reaches.
    std::mt19937 random(7);
    std::string text;
    std::string open;
    while (text.size() < 400'000) {
        const auto choice = random() % 40;
        if (choice == 0) {
            const std::size_t kind = random() % 3;
            text += "([{"[kind];
            open += ")]}"[kind];
        } else if (choice == 1 && !open.empty()) {
            text += open.back();
            open.pop_back();
        } else {
            text += 'a';
        }
    }
    const Text content = make(text);
    const std::vector<BracketPair> pairs = bracket_pairs(text);
    ASSERT_GT(pairs.size(), 1000u);
    std::size_t found = 0;
    for (int i = 0; i < 40; ++i) {
        const BracketPair pair = pairs[random() % pairs.size()];
        const std::size_t caret = pair.open;
        const std::size_t end = std::min(text.size(), caret + 2000);
        const Offsets marked =
            matched_brackets(content, caret, end, {Selection::caret(caret)}, MatchBrackets::near);
        const BracketPair* expected = touched_pair(pairs, caret);
        ASSERT_NE(expected, nullptr);
        if (expected->open + bracket_search_distance >= caret &&
            expected->close < end + bracket_search_distance) {
            EXPECT_EQ(marked, (Offsets{expected->open, expected->close})) << caret;
            ++found;
        }
    }
    EXPECT_GT(found, 10u);
}

TEST(MatchedBrackets, ABracketInAStringIsNoneWhereThereIsAHighlighter) {
    const Text content = make(R"j(f("("))j");
    fixtures::LineSpans spans;
    spans.lines[0] = {{2, 5, "string.quoted.double"}};
    const auto marked = [&](std::size_t caret, const Highlighter* highlighter) {
        return matched_brackets(content, 0, content.size(), {Selection::caret(caret)},
                                MatchBrackets::always, highlighter);
    };
    EXPECT_EQ(marked(1, &spans), (Offsets{1, 5})) << "the call, around the bracket in the string";
    EXPECT_EQ(marked(1, nullptr), Offsets{}) << "without a highlighter, the bracket is a bracket";
    EXPECT_EQ(marked(3, &spans), (Offsets{1, 5}))
        << "beside the one in the string: the pair around";
    EXPECT_EQ(marked(4, nullptr), (Offsets{3, 5})) << "without one";
    EXPECT_EQ(marked(6, &spans), (Offsets{1, 5}));
}

TEST(SelectionHighlightQuery, TakesTheSelectedTextOfOneLine) {
    const std::optional<Query> query = selection_query("ab cd", {{3, 5}});
    ASSERT_TRUE(query);
    EXPECT_EQ(query->pattern, "cd");
    EXPECT_FALSE(query->match_case);
    EXPECT_FALSE(query->whole_word);
    const std::optional<Query> exact = selection_query("ab cd", {{5, 3}}, true, true);
    ASSERT_TRUE(exact);
    EXPECT_TRUE(exact->match_case);
    EXPECT_TRUE(exact->whole_word);

    EXPECT_FALSE(selection_query("ab cd", {Selection::caret(1)}));
    EXPECT_FALSE(selection_query("ab\ncd", {{1, 4}}));
    EXPECT_FALSE(selection_query("ab\ncd", {{0, 3}}));
    EXPECT_FALSE(selection_query("a \t b", {{1, 4}}));
    EXPECT_TRUE(selection_query("a \t b", {{0, 2}}));
}

TEST(SelectionHighlightQuery, StopsAtTwoHundredUtf16Units) {
    EXPECT_TRUE(selection_query(std::string(300, 'a'), {{0, 200}}));
    EXPECT_FALSE(selection_query(std::string(300, 'a'), {{0, 201}}));
    // A character outside the first plane is four bytes and two units.
    std::string faces;
    for (int i = 0; i < 101; ++i) {
        faces += "\U0001F600";
    }
    EXPECT_TRUE(selection_query(faces, {{0, 400}}));
    EXPECT_FALSE(selection_query(faces, {{0, 404}}));
}

TEST(SelectionHighlightQuery, SeveralSelectionsNeedTheSameText) {
    const std::string text = "ab AB ab cd";
    EXPECT_TRUE(selection_query(text, {{0, 2}, {6, 8}}));
    EXPECT_TRUE(selection_query(text, {{0, 2}, {3, 5}}));
    EXPECT_FALSE(selection_query(text, {{0, 2}, {3, 5}}, true));
    EXPECT_FALSE(selection_query(text, {{0, 2}, {9, 11}}));
    EXPECT_FALSE(selection_query(text, {{0, 2}, Selection::caret(7)}));
}

TEST(WordHighlightQuery, LeavesAloneARunTooLongToBeAWord) {
    const std::string longest(999, 'a');
    EXPECT_EQ(word_of(longest, Selection::caret(500)), longest);
    EXPECT_EQ(word_of(". " + longest + " .", Selection::caret(2)), longest);
    EXPECT_EQ(word_of(". " + longest + " .", Selection::caret(1001)), longest);
    const std::string run = " " + std::string(5000, 'a') + " ";
    for (const std::size_t caret : {1u, 2500u, 5001u}) {
        EXPECT_EQ(word_of(run, Selection::caret(caret)), "-") << caret;
    }
    // A character that the reading would cut in two.
    std::string accented;
    for (int i = 0; i < 700; ++i) {
        accented += "\u00e9";
    }
    EXPECT_EQ(word_of(accented + " cd", Selection::caret(1401)), "cd");
}

TEST(WordHighlightQuery, TakesTheWordThatHoldsTheSelection) {
    const std::string text = "one two_2  .";
    EXPECT_EQ(word_of(text, Selection::caret(0)), "one");
    EXPECT_EQ(word_of(text, Selection::caret(3)), "one");
    EXPECT_EQ(word_of(text, Selection::caret(6)), "two_2");
    EXPECT_EQ(word_of(text, {5, 8}), "two_2");
    EXPECT_EQ(word_of(text, {4, 9}), "two_2");
    EXPECT_EQ(word_of(text, {4, 10}), "-");
    EXPECT_EQ(word_of(text, {2, 4}), "-");
    EXPECT_EQ(word_of(text, Selection::caret(10)), "-");
    EXPECT_EQ(word_of(text, Selection::caret(12)), "-");
    const std::optional<Query> query = word_highlight_query(make(text), Selection::caret(1));
    ASSERT_TRUE(query);
    EXPECT_TRUE(query->match_case);
    EXPECT_TRUE(query->whole_word);
}
