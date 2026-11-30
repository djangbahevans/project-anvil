#include "anvil/core/language_pairs.hpp"
#include "anvil/core/language_pairs_table.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <map>
#include <nlohmann/json.hpp>
#include <sstream>

using namespace anvil::core;

namespace {

std::string read_text(const std::filesystem::path& file) {
    std::ifstream stream(file, std::ios::binary);
    EXPECT_TRUE(stream.is_open()) << file;
    std::ostringstream text;
    text << stream.rdbuf();
    return text.str();
}

} // namespace

TEST(LanguagePairs, TheEntriesOfAConfigurationAreRead) {
    const ReadPairs read = read_language_pairs(R"j({
        // comment
        "brackets": [["(", ")"]],
        "autoClosingPairs": [["[", "]"], {"open": "'", "close": "'",
                              "notIn": ["string", "comment", "regex"]}],
        "surroundingPairs": [["<", ">"], {"open": "`", "close": "`"}],
        "autoCloseBefore": ";)",
    })j");
    EXPECT_TRUE(read.problems.empty());
    EXPECT_EQ(read.pairs.brackets, (std::vector<CharacterPair>{{"(", ")"}}));
    EXPECT_EQ(read.pairs.auto_closing,
              (std::vector<AutoClosingPair>{{"[", "]"}, {"'", "'", false, false, false}}));
    EXPECT_EQ(read.pairs.surrounding, (std::vector<CharacterPair>{{"<", ">"}, {"`", "`"}}));
    EXPECT_EQ(read.pairs.auto_close_before, ";)");
}

TEST(LanguagePairs, AWrongEntryIsLeftOutWithAProblem) {
    const ReadPairs read = read_language_pairs(R"j({
        "brackets": [["(", ")"], ["["], "x"],
        "autoClosingPairs": [{"open": "["}, {"open": "'", "close": "'", "notIn": "string"},
                             {"open": "{", "close": "}", "notIn": [1]}],
        "surroundingPairs": {},
        "autoCloseBefore": 1
    })j");
    EXPECT_EQ(read.pairs.brackets, (std::vector<CharacterPair>{{"(", ")"}}));
    EXPECT_FALSE(read.pairs.auto_closing);
    EXPECT_FALSE(read.pairs.surrounding);
    EXPECT_FALSE(read.pairs.auto_close_before);
    EXPECT_EQ(read.problems.size(), 7u);
}

TEST(LanguagePairs, TextThatIsNotAConfigurationGivesNothingAndAProblem) {
    for (const char* text : {"{", "[]"}) {
        const ReadPairs read = read_language_pairs(text);
        EXPECT_TRUE(read.pairs.empty()) << text;
        EXPECT_EQ(read.problems.size(), 1u) << text;
    }
    EXPECT_TRUE(read_language_pairs("{}").problems.empty());
    EXPECT_TRUE(read_language_pairs(R"j({"autoClosingPairs": []})j").pairs.empty());
}

TEST(LanguagePairs, AnOverlayReplacesThePropertiesThatItSets) {
    const LanguagePairs base =
        read_language_pairs(R"j({"brackets": [["(", ")"]], "autoCloseBefore": ";"})j").pairs;
    const LanguagePairs overlay =
        read_language_pairs(R"j({"brackets": [["<", ">"]], "surroundingPairs": [["$", "$"]]})j")
            .pairs;
    const LanguagePairs both = base.overlaid_with(overlay);
    EXPECT_EQ(both.brackets, overlay.brackets);
    EXPECT_EQ(both.surrounding, overlay.surrounding);
    EXPECT_EQ(both.auto_close_before, ";");
    EXPECT_FALSE(both.auto_closing);
}

TEST(LanguagePairs, TheBracketsCloseAndThePairsSurroundWhereTheConfigurationSaysNothingElse) {
    LanguageComments comments;
    comments.block = BlockComment{"/*", "*/"};
    const PairRules brackets_only =
        pair_rules(read_language_pairs(R"j({"brackets": [["(", ")"]]})j").pairs, comments);
    EXPECT_EQ(brackets_only.closing, (std::vector<AutoClosingPair>{{"(", ")"}}));
    EXPECT_EQ(brackets_only.surrounding, (std::vector<CharacterPair>{{"(", ")"}}));
    EXPECT_EQ(brackets_only.block_comment_open, "/*");

    const PairRules closing_only = pair_rules(
        read_language_pairs(R"j({"brackets": [["(", ")"]], "autoClosingPairs": [["$", "$"]]})j")
            .pairs,
        {});
    EXPECT_EQ(closing_only.closing, (std::vector<AutoClosingPair>{{"$", "$"}}));
    EXPECT_EQ(closing_only.surrounding, (std::vector<CharacterPair>{{"$", "$"}}));
    EXPECT_TRUE(closing_only.block_comment_open.empty());
}

TEST(BuiltinLanguagePairs, PlaintextAndTheBuiltInLanguagesHaveTheirs) {
    const LanguagePairs* plaintext = builtin_language_pairs("plaintext");
    ASSERT_NE(plaintext, nullptr);
    EXPECT_EQ(plaintext->brackets->size(), 3u);
    EXPECT_FALSE(plaintext->auto_closing);
    ASSERT_NE(builtin_language_pairs("cpp"), nullptr);
    EXPECT_EQ(builtin_language_pairs("no-such-language"), nullptr);
}

// The table is what the reader makes of the language configuration files of the pinned checkout,
// merged for a language that several contributions name, in the order of the extension folders.
TEST(BuiltinLanguagePairs, TheTableIsWhatTheReaderMakesOfTheConfigurationsOfTheCheckout) {
    const std::filesystem::path extensions = std::filesystem::path(ANVIL_VSCODE_DIR) / "extensions";
    if (!std::filesystem::exists(extensions)) {
        GTEST_SKIP() << "no VS Code checkout";
    }
    std::vector<std::filesystem::path> folders;
    for (const auto& entry : std::filesystem::directory_iterator(extensions)) {
        if (entry.is_directory() && std::filesystem::exists(entry.path() / "package.json")) {
            folders.push_back(entry.path());
        }
    }
    std::ranges::sort(folders);

    std::map<std::string, LanguagePairs> expected;
    for (const std::filesystem::path& folder : folders) {
        const auto manifest = nlohmann::json::parse(read_text(folder / "package.json"));
        for (const nlohmann::json& language :
             manifest.value("contributes", nlohmann::json::object())
                 .value("languages", nlohmann::json::array())) {
            if (!language.contains("configuration")) {
                continue;
            }
            const std::string id = language.at("id").get<std::string>();
            const std::filesystem::path file =
                folder / language.at("configuration").get<std::string>();
            const ReadPairs read = read_language_pairs(read_text(file));
            EXPECT_TRUE(read.problems.empty()) << file;
            expected[id] = expected[id].overlaid_with(read.pairs);
        }
    }
    std::erase_if(expected, [](const auto& entry) { return entry.second.empty(); });
    EXPECT_GT(expected.size(), 50u);
    EXPECT_EQ(std::size(language_pairs_table), expected.size() + 1);
    for (const auto& [id, pairs] : expected) {
        const LanguagePairs* builtin = builtin_language_pairs(id);
        ASSERT_NE(builtin, nullptr) << id;
        EXPECT_TRUE(*builtin == pairs) << id;
    }
}
