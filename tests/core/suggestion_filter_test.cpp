#include "anvil/core/suggestion_filter.hpp"

#include <chrono>
#include <fstream>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

using namespace anvil::core;
using nlohmann::json;
using Positions = std::vector<std::size_t>;

namespace {

SuggestionItem item(std::string label) {
    SuggestionItem suggestion;
    suggestion.label = std::move(label);
    return suggestion;
}

std::vector<std::size_t> order_of(const std::vector<FilteredSuggestion>& result) {
    std::vector<std::size_t> order;
    for (const FilteredSuggestion& suggestion : result) {
        order.push_back(suggestion.item);
    }
    return order;
}

std::vector<std::string> labels_of(const SuggestionModel& model,
                                   const std::vector<FilteredSuggestion>& result) {
    std::vector<std::string> labels;
    for (const FilteredSuggestion& suggestion : result) {
        labels.push_back(model.items()[suggestion.item].label);
    }
    return labels;
}

using Labels = std::vector<std::string>;

SuggestionItem with_kind(std::string label, int kind) {
    SuggestionItem suggestion = item(std::move(label));
    suggestion.kind = kind;
    return suggestion;
}

} // namespace

TEST(SuggestionFilterTest, ReplaysWhatVsCodeFiltersAndOrders) {
    std::ifstream file(std::string(ANVIL_CORE_TEST_DATA_DIR) + "/suggestion_cases.json");
    const json cases = json::parse(file);
    ASSERT_EQ(cases["snippetKind"].get<int>(), snippet_kind);
    ASSERT_GT(cases["models"].size(), 100u);

    std::size_t listed = 0;
    for (const json& spec : cases["models"]) {
        std::vector<SuggestionItem> items;
        for (const json& entry : spec["items"]) {
            SuggestionItem suggestion;
            suggestion.label = entry["label"];
            if (entry.contains("filterText")) {
                suggestion.filter_text = entry["filterText"].get<std::string>();
            }
            suggestion.sort_text = entry.value("sortText", std::string());
            suggestion.preselect = entry.value("preselect", false);
            suggestion.kind = entry["kind"];
            suggestion.range_start = entry["rangeStart"];
            items.push_back(std::move(suggestion));
        }
        const std::string snippets = spec["snippets"];
        SuggestionOptions options;
        options.filter_graceful = spec["graceful"];
        options.match_on_word_start_only = spec["matchOnWordStartOnly"];
        options.snippets = snippets == "top"      ? SnippetOrder::top
                           : snippets == "bottom" ? SnippetOrder::bottom
                                                  : SnippetOrder::mixed;

        SuggestionModel model(std::move(items), spec["cursor"], options);
        for (std::size_t step = 0; step < spec["steps"].size(); ++step) {
            const std::string line = spec["steps"][step];
            const auto& actual = model.filter(line);
            const json& expected = spec["results"][step];
            ASSERT_EQ(actual.size(), expected.size()) << "line " << line;
            for (std::size_t i = 0; i < expected.size(); ++i) {
                const json& row = expected[i];
                ASSERT_EQ(actual[i].item, row[0].get<std::size_t>())
                    << "line " << line << " row " << i << " of " << spec["items"].size();
                EXPECT_EQ(actual[i].score.score, row[1].get<int>())
                    << "line " << line << " row " << i;
                EXPECT_EQ(actual[i].score.word_start, row[2].get<std::size_t>())
                    << "line " << line << " row " << i;
                Positions positions;
                for (std::size_t j = row.size(); j > 3; --j) {
                    positions.push_back(row[j - 1].get<std::size_t>() + row[2].get<std::size_t>());
                }
                EXPECT_EQ(actual[i].score.positions, positions) << "line " << line << " row " << i;
            }
            EXPECT_EQ(model.preselected(), spec["preselected"][step].get<std::size_t>())
                << "line " << line;
            listed += expected.size();
        }
    }
    EXPECT_GT(listed, 2000u);
}

TEST(SuggestionFilterTest, WithNothingTypedTheOrderIsTheSortTextThenTheLabel) {
    std::vector<SuggestionItem> items = {item("beta"), item("alpha"), item("Gamma")};
    items[0].sort_text = "0";
    items[1].sort_text = "1";
    items[2].sort_text = "1";
    SuggestionModel model(items, 0);
    const auto& result = model.filter("");
    EXPECT_EQ(labels_of(model, result), (Labels{"beta", "Gamma", "alpha"}));
    EXPECT_EQ(result[0].score.score, -100);
}

TEST(SuggestionFilterTest, TheSortTextIsComparedWithoutRegardToCase) {
    std::vector<SuggestionItem> items = {item("one"), item("two")};
    items[0].sort_text = "B";
    items[1].sort_text = "a";
    SuggestionModel model(items, 0);
    EXPECT_EQ(labels_of(model, model.filter("")), (Labels{"two", "one"}));
}

TEST(SuggestionFilterTest, KeepsWhatMatchesTheTypedTextBestFirst) {
    // A match of the case that was typed scores above one of another case.
    SuggestionModel model({item("toString"), item("console"), item("constructor"), item("Const")},
                          0);
    const auto& result = model.filter("con");
    EXPECT_EQ(labels_of(model, result), (Labels{"console", "constructor", "Const"}));
    EXPECT_EQ(result[0].score.positions, (Positions{0, 1, 2}));
}

TEST(SuggestionFilterTest, MatchesTheTextBetweenTheStartOfTheRangeAndTheCursor) {
    SuggestionItem suggestion = item("console");
    suggestion.range_start = 4;
    SuggestionModel model({suggestion}, 6);
    EXPECT_EQ(order_of(model.filter("foo.co")), (std::vector<std::size_t>{0}));
    EXPECT_TRUE(model.filter("foo.xo").empty());
}

TEST(SuggestionFilterTest, SkipsTheWhitespaceAtTheStartOfTheMatchedText) {
    SuggestionItem suggestion = item("console");
    suggestion.range_start = 0;
    SuggestionModel model({suggestion}, 4);
    const auto& result = model.filter(" \tco");
    ASSERT_EQ(result.size(), 1u);
    EXPECT_EQ(result[0].score.positions, (Positions{0, 1}));
}

TEST(SuggestionFilterTest, WhitespaceTypedAfterTheRequestIsMatched) {
    SuggestionModel model({item("b")}, 1);
    EXPECT_EQ(model.filter("b").size(), 1u);
    EXPECT_TRUE(model.filter("  b").empty());
}

TEST(SuggestionFilterTest, ACursorBeforeTheRangeMatchesNothing) {
    SuggestionItem suggestion = item("console");
    suggestion.range_start = 4;
    SuggestionModel model({suggestion}, 6);
    EXPECT_EQ(model.filter("foo.co").size(), 1u);
    const auto& result = model.filter("fo");
    ASSERT_EQ(result.size(), 1u);
    EXPECT_EQ(result[0].score.score, -100);
}

TEST(SuggestionFilterTest, TextOfOnlyWhitespaceInTheRangeMatchesEverything) {
    SuggestionModel model({item("console"), item("alpha")}, 2);
    EXPECT_EQ(model.filter("  ").size(), 2u);
}

TEST(SuggestionFilterTest, TheFilterTextDecidesWhatMatchesAndTheLabelWhatIsHighlighted) {
    SuggestionItem suggestion = item("Console");
    suggestion.filter_text = "xconsole";
    SuggestionModel model({suggestion}, 0);
    EXPECT_TRUE(model.filter("co").empty());
    const auto& result = model.filter("xc");
    ASSERT_EQ(result.size(), 1u);
    EXPECT_EQ(result[0].score.positions, (Positions{0}));
}

TEST(SuggestionFilterTest, AnEmptyFilterTextMatchesNothingOnceSomethingIsTyped) {
    SuggestionItem suggestion = item("console");
    suggestion.filter_text = "";
    SuggestionModel model({suggestion}, 0);
    EXPECT_EQ(model.filter("").size(), 1u);
    EXPECT_TRUE(model.filter("c").empty());
}

TEST(SuggestionFilterTest, ASuggestionWithoutALabelIsDropped) {
    SuggestionModel model({item(""), item("a")}, 0);
    EXPECT_EQ(order_of(model.filter("")), (std::vector<std::size_t>{1}));
}

TEST(SuggestionFilterTest, ToleratesTwoSwappedCharactersOnlyWhenGraceful) {
    SuggestionOptions strict;
    strict.filter_graceful = false;
    EXPECT_TRUE(filter_suggestions({item("console")}, 0, "cnoso", strict).empty());
    EXPECT_EQ(filter_suggestions({item("console")}, 0, "cnoso").size(), 1u);
}

TEST(SuggestionFilterTest, MoreThanTwoThousandSuggestionsAreMatchedWithoutTolerance) {
    std::vector<SuggestionItem> items = {item("console")};
    for (int i = 0; i < 2000; ++i) {
        items.push_back(item("item" + std::to_string(i)));
    }
    EXPECT_TRUE(filter_suggestions(items, 0, "cnoso").empty());
    items.resize(2000);
    EXPECT_EQ(filter_suggestions(items, 0, "cnoso").size(), 1u);
}

TEST(SuggestionFilterTest, TheFirstCharacterMayMatchAnywhereOnlyWhenAsked) {
    SuggestionOptions anywhere;
    anywhere.match_on_word_start_only = false;
    EXPECT_TRUE(filter_suggestions({item("console")}, 0, "o").empty());
    EXPECT_EQ(filter_suggestions({item("console")}, 0, "o", anywhere).size(), 1u);
}

TEST(SuggestionFilterTest, SnippetsGoWhereTheOptionPutsThem) {
    const std::vector<SuggestionItem> items = {with_kind("b", 0), with_kind("a", snippet_kind),
                                               with_kind("c", 0)};
    SuggestionOptions options;
    SuggestionModel mixed(items, 0, options);
    EXPECT_EQ(labels_of(mixed, mixed.filter("")), (Labels{"a", "b", "c"}));
    options.snippets = SnippetOrder::bottom;
    SuggestionModel bottom(items, 0, options);
    EXPECT_EQ(labels_of(bottom, bottom.filter("")), (Labels{"b", "c", "a"}));
    options.snippets = SnippetOrder::top;
    SuggestionModel top(items, 0, options);
    EXPECT_EQ(labels_of(top, top.filter("")), (Labels{"a", "b", "c"}));
    EXPECT_EQ(labels_of(top, top.filter("c")), (Labels{"c"}));
}

TEST(SuggestionFilterTest, EqualScoresKeepTheRankTheyHadBeforeWhenTypingOn) {
    // "Ab" and "abc" score alike for "ab", but "abc" scores more for "a".
    std::vector<SuggestionItem> items = {item("Ab"), item("abc")};
    items[0].sort_text = "0";
    items[1].sort_text = "1";

    SuggestionModel fresh(items, 0);
    EXPECT_EQ(labels_of(fresh, fresh.filter("ab")), (Labels{"Ab", "abc"}));

    SuggestionModel typed(items, 0);
    EXPECT_EQ(labels_of(typed, typed.filter("a")), (Labels{"abc", "Ab"}));
    EXPECT_EQ(labels_of(typed, typed.filter("ab")), (Labels{"abc", "Ab"}));
}

TEST(SuggestionFilterTest, SelectsThePreselectedOneAmongTheBestMatches) {
    std::vector<SuggestionItem> items = {item("ab"), item("ab"), item("abc")};
    items[1].preselect = true;
    items[2].preselect = true;
    SuggestionModel model(items, 0);
    model.filter("ab");
    EXPECT_EQ(model.preselected(), 1u);
    model.filter("abc");
    EXPECT_EQ(model.preselected(), 0u);
    model.filter("zz");
    EXPECT_EQ(model.preselected(), 0u);
}

TEST(SuggestionFilterTest, FiltersAFewThousandSuggestionsInAFewMilliseconds) {
    std::vector<SuggestionItem> items;
    for (int i = 0; i < 5000; ++i) {
        items.push_back(item("someFunctionName" + std::to_string(i) + "WithSuffix"));
    }
    SuggestionModel model(std::move(items), 0);
    const auto start = std::chrono::steady_clock::now();
    const auto& result = model.filter("sFN12");
    const auto elapsed = std::chrono::steady_clock::now() - start;
    EXPECT_FALSE(result.empty());
    // The bound is far above what a release build needs (bench/suggestion_bench.cpp measures it);
    // it only catches a cost that grows with something it should not.
    EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(), 2000);
}
