#include "anvil/core/fuzzy_score.hpp"
#include "anvil/core/utf.hpp"

#include <fstream>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

using namespace anvil::core;
using nlohmann::json;
using Positions = std::vector<std::size_t>;

namespace {

json load_cases() {
    std::ifstream file(std::string(ANVIL_CORE_TEST_DATA_DIR) + "/suggestion_cases.json");
    return json::parse(file);
}

// A recorded score of VS Code: the score, the offset matching started at and the offsets of the
// matched characters from the last to the first.
std::optional<FuzzyScore> score_of(const json& recorded) {
    if (recorded.is_null()) {
        return std::nullopt;
    }
    FuzzyScore score;
    score.score = recorded[0].get<int>();
    score.word_start = recorded[1].get<std::size_t>();
    for (std::size_t i = recorded.size(); i > 2; --i) {
        score.positions.push_back(recorded[i - 1].get<std::size_t>() + score.word_start);
    }
    return score;
}

std::optional<FuzzyScore> score(std::string_view pattern, std::string_view word,
                                const FuzzyScoreOptions& options = {}) {
    const std::u16string p = to_utf16(pattern);
    const std::u16string w = to_utf16(word);
    return fuzzy_score(p, fold_ascii_case(p), 0, w, fold_ascii_case(w), 0, options);
}

} // namespace

TEST(FuzzyScoreTest, ReplaysWhatVsCodeScores) {
    const json cases = load_cases();
    ASSERT_GT(cases["scores"].size(), 1000u);
    std::size_t matched = 0;
    for (const json& c : cases["scores"]) {
        const std::string pattern = c[0];
        const std::string word = c[1];
        const std::size_t pattern_start = c[2];
        const std::string variant = c[3];
        const std::u16string p = to_utf16(pattern);
        const std::u16string w = to_utf16(word);
        const std::u16string p_low = fold_ascii_case(p);
        const std::u16string w_low = fold_ascii_case(w);
        const FuzzyScoreOptions weak{.first_match_can_be_weak = true, .boost_full_match = true};

        std::optional<FuzzyScore> actual;
        if (variant == "score") {
            actual = fuzzy_score(p, p_low, pattern_start, w, w_low, 0);
        } else if (variant == "weak") {
            actual = fuzzy_score(p, p_low, pattern_start, w, w_low, 0, weak);
        } else if (variant == "noBoost") {
            actual = fuzzy_score(p, p_low, pattern_start, w, w_low, 0,
                                 {.first_match_can_be_weak = false, .boost_full_match = false});
        } else if (variant == "graceful") {
            actual = fuzzy_score_graceful(p, p_low, pattern_start, w, w_low, 0, false);
        } else if (variant == "aggressive") {
            actual = fuzzy_score_graceful(p, p_low, pattern_start, w, w_low, 0, true);
        } else if (variant == "aggressiveWeak") {
            actual = fuzzy_score_graceful(p, p_low, pattern_start, w, w_low, 0, true, weak);
        } else {
            ASSERT_EQ(variant, "any");
            actual = any_score(p, p_low, pattern_start, w, w_low, 0);
        }

        const std::optional<FuzzyScore> expected = score_of(c[4]);
        ASSERT_EQ(actual.has_value(), expected.has_value())
            << variant << " " << pattern << " in " << word << " from " << pattern_start;
        if (expected) {
            ++matched;
            EXPECT_EQ(actual->score, expected->score)
                << variant << " " << pattern << " in " << word;
            EXPECT_EQ(actual->word_start, expected->word_start)
                << variant << " " << pattern << " in " << word;
            EXPECT_EQ(actual->positions, expected->positions)
                << variant << " " << pattern << " in " << word;
        }
    }
    EXPECT_GT(matched, 3000u);
}

TEST(FuzzyScoreTest, ScoresAMatchAndReportsItsPositions) {
    const auto match = score("cno", "Console");
    ASSERT_TRUE(match);
    EXPECT_EQ(match->score, -10);
    EXPECT_EQ(match->positions, (Positions{0, 2, 4}));
}

TEST(FuzzyScoreTest, ACharacterMissingFromTheWordIsNoMatch) {
    EXPECT_FALSE(score("cnz", "Console"));
    EXPECT_FALSE(score("oc", "Console"));
}

TEST(FuzzyScoreTest, ThePatternMustBeNoLongerThanTheWord) {
    EXPECT_FALSE(score("consolee", "console"));
}

TEST(FuzzyScoreTest, TheFirstCharacterMustStartAWordUnlessTheMatchMayBeWeak) {
    EXPECT_FALSE(score("o", "console"));
    const auto weak = score("o", "console", {.first_match_can_be_weak = true});
    ASSERT_TRUE(weak);
    EXPECT_EQ(weak->positions, (Positions{1}));
}

TEST(FuzzyScoreTest, AWordThePatternSpellsOutScoresMoreWhenBoosted) {
    const auto boosted = score("abc", "abc");
    const auto plain = score("abc", "abc", {.boost_full_match = false});
    ASSERT_TRUE(boosted);
    ASSERT_TRUE(plain);
    EXPECT_EQ(boosted->score, plain->score + 2);
}

TEST(FuzzyScoreTest, PositionsCountUtf16CodeUnits) {
    // The emoji takes two code units.
    const auto match = score("fb", "🔍 fooBar");
    ASSERT_TRUE(match);
    EXPECT_EQ(match->positions, (Positions{3, 6}));
}

TEST(FuzzyScoreTest, AnEmojiIsAWordSeparator) {
    const auto match = score("fb", "☀fooBar");
    ASSERT_TRUE(match);
    EXPECT_EQ(match->positions, (Positions{1, 4}));
}

TEST(FuzzyScoreTest, OnlyTheFirst128CodeUnitsTakePart) {
    const std::string word = std::string(128, 'a') + "b";
    EXPECT_FALSE(score("ab", word));
    EXPECT_TRUE(score("aa", word));
}

TEST(FuzzyScoreTest, TheGracefulScorerToleratesTwoSwappedCharacters) {
    const std::u16string pattern = u"cno";
    const std::u16string word = u"console";
    const auto plain = fuzzy_score(pattern, pattern, 0, word, word, 0);
    ASSERT_TRUE(plain);

    const std::u16string typo = u"cnoso";
    EXPECT_FALSE(fuzzy_score(typo, typo, 0, word, word, 0));
    const auto graceful = fuzzy_score_graceful(typo, typo, 0, word, word, 0, false);
    ASSERT_TRUE(graceful);
    EXPECT_EQ(graceful->positions, (Positions{0, 1, 2, 3, 4}));
}

TEST(FuzzyScoreTest, AnyScoreFallsBackToASuffixOfThePattern) {
    const std::u16string pattern = u"xlog";
    const std::u16string word = u"console.log";
    const FuzzyScore match = any_score(pattern, pattern, 0, word, word, 0);
    EXPECT_EQ(match.score, -6);
    EXPECT_EQ(match.positions, (Positions{8, 9, 10}));

    const std::u16string none = u"zzz";
    const FuzzyScore nothing = any_score(none, none, 0, word, word, 0);
    EXPECT_EQ(nothing.score, 0);
    EXPECT_TRUE(nothing.positions.empty());
}

TEST(FuzzyScoreTest, AnyScoreStartsAtMostAtThe13thCharacterOfThePattern) {
    const std::u16string word = u"console.log";
    const std::u16string twelve = u"xxxxxxxxxxxxlog";
    EXPECT_EQ(any_score(twelve, twelve, 0, word, word, 0).positions, (Positions{8, 9, 10}));
    const std::u16string thirteen = u"xxxxxxxxxxxxxlog";
    EXPECT_TRUE(any_score(thirteen, thirteen, 0, word, word, 0).positions.empty());
}

TEST(FuzzyScoreTest, TheDefaultScoreIsBelowEveryMatch) {
    const FuzzyScore none = default_score();
    EXPECT_EQ(none.score, -100);
    EXPECT_TRUE(none.positions.empty());
}
