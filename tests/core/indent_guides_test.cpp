// Tests of the indent guides: the cases recorded from VS Code
// (tests/core/data/indent_guide_cases.json, `node scripts/generate-indent-guide-cases.mjs`) and
// cases written out for what they do not show.
#include "anvil/core/indent_guides.hpp"

#include <algorithm>
#include <fstream>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

using namespace anvil::core;
using json = nlohmann::json;

namespace {

Text make(const std::string& text) {
    return *Text::from_utf8(text);
}

using Levels = std::vector<std::size_t>;

std::string repeated(const std::string& line, std::size_t count) {
    std::string text;
    for (std::size_t i = 0; i < count; ++i) {
        text += line;
    }
    return text;
}

} // namespace

TEST(IndentGuides, TheRecordedCasesGiveVsCodesGuides) {
    std::ifstream file(std::string(ANVIL_CORE_TEST_DATA_DIR) + "/indent_guide_cases.json");
    const json data = json::parse(file);
    const json& cases = data["cases"];
    ASSERT_GT(cases.size(), 1000u);
    std::size_t blank_offside = 0;
    int failures = 0;
    for (std::size_t i = 0; i < cases.size() && failures < 5; ++i) {
        const json& entry = cases[i];
        std::string joined;
        for (std::size_t line = 0; line < entry["lines"].size(); ++line) {
            joined += (line ? "\n" : "") + entry["lines"][line].get<std::string>();
        }
        const Text text = make(joined);
        const auto tab_size = entry["tabSize"].get<std::size_t>();
        const bool off_side = entry["offSide"].get<bool>();
        blank_offside += off_side;
        const auto expected = entry["guides"].get<Levels>();
        const Levels levels =
            indent_guide_levels(text, 0, text.line_count() - 1, tab_size, off_side);
        EXPECT_EQ(levels, expected) << "case " << i << ": " << entry.dump();
        failures += levels != expected;
        for (std::size_t q = 0; q < entry["queries"].size(); ++q) {
            const auto query = entry["queries"][q].get<std::vector<std::size_t>>();
            const auto active = entry["active"][q].get<std::vector<std::size_t>>();
            const ActiveIndentGuide guide =
                active_indent_guide(text, query[0], query[1], query[2], tab_size, off_side);
            const ActiveIndentGuide wanted{active[0], active[1], active[2]};
            EXPECT_EQ(guide, wanted)
                << "case " << i << " query " << q << ": got " << guide.first_line << ".."
                << guide.last_line << " at " << guide.level << "; " << entry.dump();
            failures += !(guide == wanted);
        }
    }
    EXPECT_GT(blank_offside, 100u);
}

TEST(IndentGuides, APartOfTheLinesHasTheNumbersItHasInTheWhole) {
    const Text text = make("a\n    b\n\n        c\n\n\n    d\n\ne");
    const Levels all = indent_guide_levels(text, 0, 8, 4, false);
    EXPECT_EQ(all, (Levels{0, 1, 2, 2, 2, 2, 1, 1, 0}));
    for (std::size_t first = 0; first < all.size(); ++first) {
        for (std::size_t last = first; last < all.size(); ++last) {
            EXPECT_EQ(indent_guide_levels(text, first, last, 4, false),
                      Levels(all.begin() + static_cast<std::ptrdiff_t>(first),
                             all.begin() + static_cast<std::ptrdiff_t>(last) + 1))
                << first << " " << last;
        }
    }
    EXPECT_EQ(indent_guide_levels(text, 8, 50, 4, false), (Levels{0}));
}

TEST(IndentGuides, ALineBreakOfTwoCharactersIsNoText) {
    EXPECT_EQ(indent_guide_levels(make("    a\r\n\r\n    b"), 0, 2, 4, false), (Levels{1, 1, 1}));
}

TEST(IndentGuides, BlankLinesAreLookedThroughOnlySoFar) {
    const auto level_at = [](std::size_t blanks, std::size_t line) {
        const Text text = make("    a\n" + repeated("\n", blanks) + "    b");
        return indent_guide_levels(text, line, line, 4, false).front();
    };
    // The farthest line looked at is the one `indent_guide_reach` lines away.
    EXPECT_EQ(level_at(indent_guide_reach, 1), 1u);
    EXPECT_EQ(level_at(indent_guide_reach, indent_guide_reach), 1u);
    EXPECT_EQ(level_at(indent_guide_reach + 1, 1), 0u);
    EXPECT_EQ(level_at(indent_guide_reach + 1, indent_guide_reach + 1), 0u);
}

TEST(IndentGuides, TheBlockAroundACaretIsFollowedOnlySoFar) {
    const std::size_t lines = 3 * indent_guide_reach;
    const Text text = make("{\n" + repeated("    x\n", lines) + "}");
    const std::size_t middle = lines / 2;
    const ActiveIndentGuide guide = active_indent_guide(text, middle, 0, lines + 1, 4, false);
    EXPECT_EQ(guide,
              (ActiveIndentGuide{middle - indent_guide_reach, middle + indent_guide_reach, 1}));
    // The ends of the block are not looked for beyond what is on screen.
    EXPECT_EQ(active_indent_guide(text, middle, middle - 10, middle + 20, 4, false),
              (ActiveIndentGuide{middle - 10, middle + 20, 1}));
}
